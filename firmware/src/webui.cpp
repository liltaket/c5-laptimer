// The web GUI's server side: state as JSON, settings and laps.
//
// The LapRF core belongs to the scan task. The page never touches it: the
// scan task publishes a snapshot ten times a second (publish), and settings
// from the page go into a queue as ordinary LapRF frames that the scan task
// hands to the core (drain). LiveTime then sees the same configuration.
#include <stdarg.h>

#include <atomic>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "c5lt.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "hwapi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "laprf_usb.h"
#include "timing.h"

#include "webui_page.h"

namespace webui {
namespace {

const char* kTag = "webui";
constexpr unsigned kSlots = laprf::kSeats;
constexpr int kLaps = 64;
constexpr int kLapsShown = 40;
constexpr unsigned kCommands = 4;   // settings from the page waiting for the scan task

struct Lap {
    uint32_t id;
    uint8_t slot;
    uint32_t atMs;    // board time of the pass
    uint32_t lapMs;   // since the same pilot's previous pass; 0 = first pass
};

struct Command {
    uint8_t size;
    uint8_t bytes[96];
};

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
laprf::SeatInfo seats[kSlots];
uint32_t minimumLapMs = 0;
uint16_t exitDrop = 0;
bool published = false;
// Frames queued for the scan task, handed to the core, and shown in the
// snapshot: the seats are current when the last equals the first.
std::atomic<uint32_t> framesQueued{0};
uint32_t framesDrained = 0;   // scan task
uint32_t framesShown = 0;     // under lock
Lap* laps;               // ring, in begin()'s memory
uint32_t nextLapId = 1;
uint64_t lastPassUs[kSlots];
uint32_t bestLapMs[kSlots];
QueueHandle_t commands;
volatile bool clearRequested = false;
volatile int exitDropRequest = -1;   // from the page, for the scan task

// ---- LapRF frames from the page ----

struct Writer {
    uint8_t raw[96];
    size_t size = 7;   // SOR, length, CRC, type
    bool add(uint8_t tag, const void* value, uint8_t length) {
        if (size + 2 + length + 1 > sizeof raw) return false;
        raw[size++] = tag;
        raw[size++] = length;
        memcpy(raw + size, value, length);
        size += length;
        return true;
    }
    bool add8(uint8_t tag, uint8_t v) { return add(tag, &v, 1); }
    bool add16(uint8_t tag, uint16_t v) {
        uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
        return add(tag, b, 2);
    }
    bool addFloat(uint8_t tag, float v) {
        uint8_t b[4];
        memcpy(b, &v, 4);   // little-endian IEEE 754, as LapRF
        return add(tag, b, 4);
    }
    // Finishes the frame and queues it for the scan task.
    bool queue(uint16_t type) {
        raw[0] = 0x5A;
        size_t total = size + 1;
        raw[1] = (uint8_t)total;
        raw[2] = (uint8_t)(total >> 8);
        raw[3] = raw[4] = 0;
        raw[5] = (uint8_t)type;
        raw[6] = (uint8_t)(type >> 8);
        raw[size] = 0x5B;
        uint16_t crc = laprf::crc16Arc(raw, total);
        raw[3] = (uint8_t)crc;
        raw[4] = (uint8_t)(crc >> 8);
        Command c = {};
        c.bytes[c.size++] = raw[0];
        for (size_t i = 1; i + 1 < total; ++i) {
            uint8_t b = raw[i];
            if (c.size + 2 >= sizeof c.bytes) return false;
            if (b == 0x5A || b == 0x5B || b == 0x5C) {
                c.bytes[c.size++] = 0x5C;
                c.bytes[c.size++] = (uint8_t)(b + 0x40);
            } else {
                c.bytes[c.size++] = b;
            }
        }
        c.bytes[c.size++] = raw[total - 1];
        if (!commands || xQueueSend(commands, &c, pdMS_TO_TICKS(100)) != pdTRUE) return false;
        ++framesQueued;
        return true;
    }
};

// ---- HTTP helpers ----

esp_err_t sendJson(httpd_req_t* req, const char* text, size_t n) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, text, n);
}

esp_err_t replyOk(httpd_req_t* req, bool ok, const char* problem) {
    if (ok) return sendJson(req, "{\"ok\":true}", 11);
    char text[120];
    int n = snprintf(text, sizeof text, "{\"ok\":false,\"error\":\"%s\"}", problem);
    httpd_resp_set_status(req, "400 Bad Request");
    return sendJson(req, text, n);
}

// Reads a small form-encoded body.
bool body(httpd_req_t* req, char* out, size_t cap) {
    size_t total = req->content_len;
    if (total >= cap) return false;
    size_t got = 0;
    while (got < total) {
        int n = httpd_req_recv(req, out + got, total - got);
        if (n <= 0) return false;
        got += n;
    }
    out[got] = 0;
    return true;
}

bool intField(const char* form, const char* key, long* value) {
    char v[16];
    if (httpd_query_key_value(form, key, v, sizeof v) != ESP_OK) return false;
    char* end = nullptr;
    *value = strtol(v, &end, 10);
    return end && end != v && *end == 0;
}

bool colourField(const char* form, const char* key, uint8_t rgb[3]) {
    char v[16];   // "#rrggbb", "%23rrggbb" when encoded
    if (httpd_query_key_value(form, key, v, sizeof v) != ESP_OK) return false;
    const char* hex = v;
    if (hex[0] == '#') ++hex;
    else if (!strncmp(hex, "%23", 3)) hex += 3;
    if (strlen(hex) != 6) return false;
    char* end = nullptr;
    unsigned long x = strtoul(hex, &end, 16);
    if (!end || *end) return false;
    rgb[0] = (uint8_t)(x >> 16), rgb[1] = (uint8_t)(x >> 8), rgb[2] = (uint8_t)x;
    return true;
}

// ---- pages ----

// The page changes only with the firmware: the browser revalidates it with
// its ETag (a hash of the page) and gets a 304 instead of the page again.
esp_err_t page(httpd_req_t* req) {
    char tag[sizeof kWebuiPageEtag];
    httpd_resp_set_hdr(req, "ETag", kWebuiPageEtag);
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    if (httpd_req_get_hdr_value_str(req, "If-None-Match", tag, sizeof tag) == ESP_OK && !strcmp(tag, kWebuiPageEtag)) {
        httpd_resp_set_status(req, "304 Not Modified");
        return httpd_resp_send(req, nullptr, 0);
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    return httpd_resp_send(req, reinterpret_cast<const char*>(kWebuiPage), kWebuiPageSize);
}

// A reply sent in chunks from a small buffer on the handler's stack, so a
// poll needs no heap block of the reply's size.
class Chunks {
public:
    explicit Chunks(httpd_req_t* req) : req_(req) {}
    void add(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        va_list args;
        va_start(args, fmt);
        int w = vsnprintf(buf_ + n_, sizeof buf_ - n_, fmt, args);
        va_end(args);
        if (w >= 0 && (size_t)w >= sizeof buf_ - n_) {
            flush();
            va_start(args, fmt);
            w = vsnprintf(buf_, sizeof buf_, fmt, args);
            va_end(args);
        }
        if (w < 0 || (size_t)w >= sizeof buf_ - n_) {
            ok_ = false;   // one item longer than the buffer: never sent cut short
            return;
        }
        n_ += (size_t)w;
    }
    // Room for `size` bytes, written straight into the buffer at write();
    // nullptr if it can never fit.
    char* reserve(size_t size) {
        if (size > sizeof buf_) return nullptr;
        if (size > sizeof buf_ - n_) flush();
        return buf_ + n_;
    }
    void wrote(size_t size) { n_ += size; }
    esp_err_t finish() {
        flush();
        if (!ok_) return ESP_FAIL;   // the server closes the connection: the page sees an error
        return httpd_resp_send_chunk(req_, nullptr, 0);
    }

private:
    void flush() {
        if (n_ && ok_ && httpd_resp_send_chunk(req_, buf_, n_) != ESP_OK) ok_ = false;
        n_ = 0;
    }
    httpd_req_t* req_;
    char buf_[512];
    size_t n_ = 0;
    bool ok_ = true;
};

esp_err_t state(httpd_req_t* req) {
    laprf::SeatInfo s[kSlots];
    uint32_t minLap, best[kSlots];
    uint16_t drop;
    bool have;
    portENTER_CRITICAL(&lock);
    memcpy(s, seats, sizeof s);
    memcpy(best, bestLapMs, sizeof best);
    minLap = minimumLapMs;
    drop = exitDrop;
    have = published;
    portEXIT_CRITICAL(&lock);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    Chunks out(req);
    int64_t nowUs = esp_timer_get_time();
    char host[netname::kMaxName + 1];
    netname::get(host);   // a-z, 0-9 and '-' only: safe in JSON
    // ready: the scan task has published at least once; scan: whether the
    // receiver is actually scanning, so a radio fault never looks live.
    out.add("{\"up\":%lld,\"now\":%lld,\"ready\":%s,\"scan\":\"%s\",\"scanning\":%s,\"minLap\":%lu,\"drop\":%u,"
            "\"name\":\"%s\",",
            (long long)(nowUs / 1000000), (long long)(nowUs / 1000), have ? "true" : "false", timing::scanStateName(),
            timing::scanning() ? "true" : "false", (unsigned long)minLap, (unsigned)drop, host);
    // One-line summaries of the board's parts, from their status texts (at
    // most kLine - 1 characters each).
    constexpr size_t kLine = 220;
    auto text = [&](const char* key, size_t (*describe)(char*, size_t)) {
        out.add("\"%s\":\"", key);
        char* line = out.reserve(kLine);
        size_t m = line ? describe(line, kLine) : 0;
        while (m && (line[m - 1] == '\n' || line[m - 1] == ' ')) --m;
        for (size_t i = 0; i < m; ++i)
            if (line[i] == '"' || line[i] == '\\' || line[i] == '\n') line[i] = ' ';
        out.wrote(m);
        out.add("\",");
    };
    text("eth", eth::describe);
    text("laprf", laprftcp::describe);
    text("power", power::describe);
    text("gps", gps::describe);
    out.add("\"slots\":[");
    for (unsigned i = 0; i < kSlots; ++i)
        out.add("%s{\"on\":%d,\"f\":%u,\"b\":%u,\"c\":%u,\"t\":%.0f,\"g\":%u,\"r\":%u,\"n\":%lu,\"best\":%lu}",
                i ? "," : "", s[i].enabled ? 1 : 0, s[i].frequency, s[i].band, s[i].channel,
                (double)s[i].threshold, s[i].gain, s[i].rssi, (unsigned long)s[i].passCount,
                (unsigned long)best[i]);
    out.add("],\"laps\":[");
    Lap recent[kLapsShown];
    int count = 0;
    portENTER_CRITICAL(&lock);
    if (laps) {
        for (uint32_t id = nextLapId; id-- > 1 && count < kLapsShown;) {
            const Lap& l = laps[id % kLaps];
            if (l.id != id) break;
            recent[count++] = l;
        }
    }
    portEXIT_CRITICAL(&lock);
    for (int i = 0; i < count; ++i)
        out.add("%s{\"id\":%lu,\"s\":%u,\"at\":%lu,\"lap\":%lu}", i ? "," : "", (unsigned long)recent[i].id,
                recent[i].slot + 1, (unsigned long)recent[i].atMs, (unsigned long)recent[i].lapMs);
    leds::Settings l = leds::get();
    out.add("],\"leds\":{\"brightness\":%u,\"idle\":\"#%02x%02x%02x\",\"flashMs\":%u,\"beep\":%s,\"pilot\":[",
            l.brightness, l.idle[0], l.idle[1], l.idle[2], l.flashMs, l.beep ? "true" : "false");
    for (int i = 0; i < leds::kPilots; ++i)
        out.add("%s\"#%02x%02x%02x\"", i ? "," : "", l.pilot[i][0], l.pilot[i][1], l.pilot[i][2]);
    out.add("]}}");
    return out.finish();
}

// Seat 1-8; a checked frequency and threshold, gain -1 unchanged.
bool slotFrame(unsigned slot, bool on, uint16_t f, uint16_t t, int g) {
    Writer w;
    // Band and channel 0: an explicit custom frequency (laprf_usb.cpp).
    bool ok = w.add8(1, (uint8_t)slot) && w.add16(0x20, (uint16_t)on) && w.add16(0x21, 0) && w.add16(0x22, 0) &&
              w.addFloat(0x23, (float)t) && (g < 0 || w.add16(0x24, (uint16_t)g)) &&
              w.add16(0x25, (uint16_t)(on ? f : (f >= 5180 && f <= 5917 ? f : 0))) && w.queue(0xDA02);
    ESP_LOGW(kTag, "slot %u: %s %u MHz threshold %u%s", slot, on ? "on" : "off", f, t, ok ? "" : " (not queued)");
    return ok;
}

// slot=1..8&on=0|1&f=MHz&t=threshold[&g=gain 0..89]
esp_err_t setSlot(httpd_req_t* req) {
    char form[160];
    long slot, on, f, t, g = -1;
    if (!body(req, form, sizeof form) || !intField(form, "slot", &slot) || !intField(form, "on", &on) ||
        !intField(form, "f", &f) || !intField(form, "t", &t))
        return replyOk(req, false, "need slot, on, f and t");
    if (intField(form, "g", &g) && (g < 0 || g > 89)) return replyOk(req, false, "gain must be 0-89");
    if (g < 0) g = -1;   // no gain given: unchanged
    if (slot < 1 || slot > (long)kSlots || on < 0 || on > 1 || t < 0 || t > 4096)
        return replyOk(req, false, "value out of range");
    if (on && (f < 5180 || f > 5917)) return replyOk(req, false, "frequency must be 5180-5917 MHz");
    return replyOk(req, slotFrame((unsigned)slot, on, (uint16_t)f, (uint16_t)t, (int)g), "busy, try again");
}

// Saves the RF settings like LiveTime's Save (settings record, tag 0x25 = 1).
bool saveFrame() {
    Writer w;
    bool ok = w.add8(0x25, 1) && w.queue(0xDA07);
    ESP_LOGW(kTag, "save requested");
    return ok;
}

esp_err_t save(httpd_req_t* req) { return replyOk(req, saveFrame(), "busy, try again"); }

// drop=wire units: a pass ends this far below the threshold. Saved at once.
esp_err_t setPassEnd(httpd_req_t* req) {
    char form[48];
    long drop;
    if (!body(req, form, sizeof form) || !intField(form, "drop", &drop))
        return replyOk(req, false, "need drop");
    if (drop < laprf::kMinExitDrop || drop > laprf::kMaxExitDrop) return replyOk(req, false, "value out of range");
    exitDropRequest = (int)drop;
    return replyOk(req, true, "");
}

// name=<network name>: the timer answers at <name>.local.
esp_err_t setName(httpd_req_t* req) {
    char form[96], v[netname::kMaxName + 2];
    if (!body(req, form, sizeof form) || httpd_query_key_value(form, "name", v, sizeof v) != ESP_OK)
        return replyOk(req, false, "need name (1-32 letters, digits or -)");
    return replyOk(req, netname::set(v), "use 1-32 letters, digits or -, not starting or ending with -");
}

esp_err_t clearLaps(httpd_req_t* req) {
    clearRequested = true;
    return replyOk(req, true, "");
}

// brightness=0..100&idle=#rrggbb&p1..p8=#rrggbb&flashMs=50..3000&beep=0|1
esp_err_t setLeds(httpd_req_t* req) {
    char form[400];
    if (!body(req, form, sizeof form)) return replyOk(req, false, "bad request");
    leds::Settings s = leds::get();
    long v;
    if (intField(form, "brightness", &v) && v >= 0 && v <= 100) s.brightness = (uint8_t)v;
    if (intField(form, "flashMs", &v) && v >= 50 && v <= 3000) s.flashMs = (uint16_t)v;
    if (intField(form, "beep", &v)) s.beep = v != 0;
    colourField(form, "idle", s.idle);
    for (int i = 0; i < leds::kPilots; ++i) {
        char key[4] = {'p', (char)('1' + i), 0};
        colourField(form, key, s.pilot[i]);
    }
    bool ok = leds::set(s, true);
    return replyOk(req, ok, "could not save");
}

esp_err_t testLeds(httpd_req_t* req) {
    leds::test();
    return replyOk(req, true, "");
}

void addPage(httpd_handle_t server, const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*)) {
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = method;
    u.handler = handler;
    if (httpd_register_uri_handler(server, &u) != ESP_OK) ESP_LOGE(kTag, "cannot register %s", uri);
}

}  // namespace

void begin(httpd_handle_t server) {
    // In LP RAM when it has room: none of this feeds DMA, and the main
    // SRAM's DMA-capable heap is what Ethernet runs short of.
    struct Memory {
        Lap laps[kLaps];
        StaticQueue_t queue;
        uint8_t commands[kCommands * sizeof(Command)];
    };
    Memory* m = (Memory*)heap_caps_calloc_prefer(1, sizeof(Memory), 2, MALLOC_CAP_RTCRAM, MALLOC_CAP_8BIT);
    if (m) {
        laps = m->laps;
        commands = xQueueCreateStatic(kCommands, sizeof(Command), m->commands, &m->queue);
    } else {
        ESP_LOGE(kTag, "no memory for laps and settings");
    }
    addPage(server, "/", HTTP_GET, page);
    addPage(server, "/api/state", HTTP_GET, state);
    addPage(server, "/api/slot", HTTP_POST, setSlot);
    addPage(server, "/api/save", HTTP_POST, save);
    addPage(server, "/api/laps/clear", HTTP_POST, clearLaps);
    addPage(server, "/api/passend", HTTP_POST, setPassEnd);
    addPage(server, "/api/name", HTTP_POST, setName);
    addPage(server, "/api/leds", HTTP_POST, setLeds);
    addPage(server, "/api/leds/test", HTTP_POST, testLeds);
    hwapi::registerHandlers(server);   // eth.cpp's max_uri_handlers must leave room
}

// ---- scan task side ----

void publish(const laprf::Core& core, uint64_t nowUs) {
    static uint64_t next = 0;
    bool changed = framesDrained != framesShown;   // read by the scan task only, which writes both
    if (nowUs < next && !changed) return;
    next = nowUs + 100000;
    laprf::SeatInfo s[kSlots];
    for (unsigned i = 0; i < kSlots; ++i) s[i] = core.seatInfo(i);
    portENTER_CRITICAL(&lock);
    memcpy(seats, s, sizeof s);
    minimumLapMs = core.minimumLapMs();
    exitDrop = core.exitDrop();
    published = true;
    framesShown = framesDrained;
    portEXIT_CRITICAL(&lock);
}

void drain(laprf::Core& core, uint64_t nowUs) {
    Command c;
    while (commands && xQueueReceive(commands, &c, 0) == pdTRUE) {
        core.injectFrame(c.bytes, c.size, nowUs);
        ++framesDrained;
    }
    int drop = exitDropRequest;
    if (drop >= 0) {
        exitDropRequest = -1;
        if (!core.setExitDrop((uint16_t)drop, true)) ESP_LOGW(kTag, "pass end %d: not saved", drop);
    }
    if (clearRequested) {
        clearRequested = false;
        portENTER_CRITICAL(&lock);
        if (laps) memset(laps, 0, kLaps * sizeof(Lap));
        memset(lastPassUs, 0, sizeof lastPassUs);
        memset(bestLapMs, 0, sizeof bestLapMs);
        portEXIT_CRITICAL(&lock);
    }
}

bool seatSnapshot(laprf::SeatInfo out[laprf::kSeats]) {
    portENTER_CRITICAL(&lock);
    memcpy(out, seats, sizeof seats);
    bool current = published && framesShown == framesQueued.load();
    portEXIT_CRITICAL(&lock);
    return current;
}

bool queueSlot(unsigned seat0Based, bool on, uint16_t mhz, uint16_t threshold, int gain) {
    return seat0Based < kSlots && slotFrame(seat0Based + 1, on, mhz, threshold, gain) && saveFrame();
}

void pass(uint8_t slot, uint64_t peakMonoUs, uint16_t peak) {
    (void)peak;
    if (slot >= kSlots) return;
    portENTER_CRITICAL(&lock);
    uint32_t lapMs = lastPassUs[slot] ? (uint32_t)((peakMonoUs - lastPassUs[slot]) / 1000) : 0;
    lastPassUs[slot] = peakMonoUs;
    if (lapMs && (!bestLapMs[slot] || lapMs < bestLapMs[slot])) bestLapMs[slot] = lapMs;
    if (laps) {
        Lap& l = laps[nextLapId % kLaps];
        l.id = nextLapId++;
        l.slot = slot;
        l.atMs = (uint32_t)(peakMonoUs / 1000);
        l.lapMs = lapMs;
    }
    portEXIT_CRITICAL(&lock);
    leds::pass(slot);
}

}  // namespace webui
