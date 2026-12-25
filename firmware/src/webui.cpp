// The web page's server side: the page (../../web/index.html, shared with the
// base station) and its API on the timer itself. GET /api/state and POST
// /api/cmd answer as the base station's do (the contract is in the page's
// header comment), with "via":"timer"; GET /api/timer and the POSTs below
// are the timer's own settings, which only a direct page shows.
//
// The LapRF core belongs to the scan task. The page never touches it: the
// scan task publishes a snapshot ten times a second (publish), and settings
// from the page go into a queue as ordinary LapRF frames that the scan task
// hands to the core (drain). LiveTime then sees the same configuration. The
// pass finder's settings and calibration steps (cmd=detect, cmd=calibrate)
// go the same way, as changes the scan task applies to the finder.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <new>

#include "c5lt.h"
#include "detect_json.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "hwapi.h"
#include "ledlab.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "gate_link.h"
#include "gps.h"
#include "lap_json.h"
#include "lap_log.h"
#include "laprf_tcp.h"
#include "laprf_usb.h"
#include "lora.h"
#include "mode_log.h"
#include "ntp.h"
#include "pair_api.h"
#include "power.h"
#include "saving.h"
#include "saving_logic.h"
#include "power_logic.h"
#include "race.h"
#include "race_json.h"
#include "restart.h"
#include "timing.h"
#include "wall_time.h"

#include "webui_page.h"
#include "web_handler.h"

namespace webui {
namespace {

const char* kTag = "webui";
constexpr unsigned kSlots = laprf::kSeats;
constexpr unsigned kPasses = 512;         // kept for the page: a session of rounds
constexpr unsigned kPassesPerAnswer = 32;
constexpr unsigned kCommands = 4;   // settings from the page waiting for the scan task
constexpr unsigned kChanges = 4;     // pass finder changes from the page

struct Pass {
    uint32_t id;      // from 1 in each start (c5lt::bootId())
    uint32_t atMs;    // the peak, in milliseconds since boot
    uint16_t peak;
    uint8_t slot;
};



struct Command {
    uint8_t size;   // 0: queueGuest(bytes[0])
    uint8_t bytes[96];
};

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
laprf::SeatInfo seats[kSlots];
uint32_t minimumLapMs = 0;
detect::Common common;
detect::SeatView* views;        // kSlots, in begin()'s memory
detect::SeatView* stateViews;   // kSlots: state()'s copy
bool published = false;
// Frames queued for the scan task, handed to the core, and shown in the
// snapshot: the seats are current when the last equals the first.
std::atomic<uint32_t> framesQueued{0};
uint32_t framesDrained = 0;   // scan task
uint32_t framesShown = 0;     // under lock
std::atomic<uint32_t> changesQueued{0};   // pass finder changes, counted the same way
uint32_t changesDrained = 0;              // scan task
uint32_t changesShown = 0;                // under lock
detect::Mode modeAsked;                   // under lock: the last one queued, while changes are not shown yet
Pass* passes;            // ring, in begin()'s memory
uint32_t nextPassId = 1;
QueueHandle_t commands;
QueueHandle_t changes;   // detect::Change, for the scan task
bool changedDetect = false;   // scan task: publish at once
walltime::Clock* wall;   // in begin()'s memory; the web server's task only

// ---- LapRF frames from the page ----

bool queueCommand(const Command& c) {
    if (!commands || xQueueSend(commands, &c, pdMS_TO_TICKS(100)) != pdTRUE) return false;
    ++framesQueued;
    return true;
}

// Queues one escaped frame (laprf::rfSetupFrame, saveFrame) for the scan task.
bool queueFrame(const uint8_t* frame, size_t n) {
    Command c = {};
    if (!n || n > sizeof c.bytes) return false;
    memcpy(c.bytes, frame, n);
    c.size = (uint8_t)n;
    return queueCommand(c);
}

// ---- HTTP helpers ----

esp_err_t sendJson(httpd_req_t* req, const char* text, size_t n) {
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, text, n);
}

esp_err_t replyOk(httpd_req_t* req, bool ok, const char* problem) {
    if (ok) return sendJson(req, "{\"ok\":true}", 11);
    httpd_resp_set_status(req, "400 Bad Request");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    // In parts: no buffer that a longer reason could outgrow.
    esp_err_t sent = httpd_resp_sendstr_chunk(req, "{\"ok\":false,\"error\":\"");
    if (sent == ESP_OK) sent = httpd_resp_sendstr_chunk(req, problem);
    if (sent == ESP_OK) sent = httpd_resp_sendstr_chunk(req, "\"}");
    return sent == ESP_OK ? httpd_resp_sendstr_chunk(req, nullptr) : sent;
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
        return webhandler::end(req_);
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

// "detect": the pass finder's settings and each seat's calibration
// (detect_json.h).
void addDetect(Chunks& out, const detect::Common& c, const detect::SeatView* d) {
    out.add("\"detect\":{");
    char* at = out.reserve(detectjson::kPartCap);
    size_t n = at ? detectjson::settings(c, at, detectjson::kPartCap) : 0;
    out.wrote(n);
    out.add(",\"seats\":[");
    for (unsigned i = 0; i < kSlots; ++i) {
        if (i) out.add(",");
        at = out.reserve(detectjson::kPartCap);
        n = at ? detectjson::seat(d[i], at, detectjson::kPartCap) : 0;
        out.wrote(n);
    }
    out.add("]},");
}

// The time of day now, from the GPS while it is locked, a time server, or as
// held.
// Dates only: laps and rounds are on the timer's own clock.
bool utcNow(int64_t nowUs, int64_t* utcMs) {
    if (!wall) return false;
    int64_t utcUs;
    uint32_t errorMs;
    if (gps::toUtcUs(nowUs, &utcUs, &errorMs)) wall->gps(nowUs / 1000, utcUs / 1000, errorMs);
    if (ntp::utc(nowUs, utcMs, &errorMs)) wall->ntp(nowUs / 1000, *utcMs, errorMs);
    char text[80];
    if (wall->news(text, sizeof text)) ESP_LOGW(kTag, "time: %s", text);
    return wall->utc(nowUs / 1000, utcMs);
}

// GET and POST /api/time (wall_time.h).
esp_err_t timeOfDay(httpd_req_t* req) {
    char form[160] = "", out[256];
    bool post = req->method == HTTP_POST;
    if (post && !body(req, form, sizeof form)) return replyOk(req, false, "bad request");
    int64_t nowUs = esp_timer_get_time(), utcMs;
    utcNow(nowUs, &utcMs);
    size_t n = 0;
    int status = wall ? wall->api(post ? "POST" : "GET", form, c5lt::bootId(), nowUs / 1000, out, sizeof out, &n) : 500;
    const bool known = utcNow(nowUs, &utcMs);   // logs what came of it
    laps::Record date;
    if (post && status == 200 && known &&
        laps::dateRecord(c5lt::bootId(), (uint32_t)(nowUs / 1000), utcMs, (uint8_t)wall->from(), &date))
        laplog::told(date);
    if (status == 409) httpd_resp_set_status(req, "409 Conflict");
    else if (status == 400) httpd_resp_set_status(req, "400 Bad Request");
    else if (status != 200) return httpd_resp_send_500(req);
    return sendJson(req, out, n);
}

// GET /api/state?since=N: the timer, its seats and the passes numbered above
// N, as the base station answers (the page's header comment).
esp_err_t state(httpd_req_t* req) {
    char query[32], v[12];
    long since = 0;
    if (httpd_req_get_url_query_str(req, query, sizeof query) == ESP_OK &&
        httpd_query_key_value(query, "since", v, sizeof v) == ESP_OK)
        since = strtol(v, nullptr, 10);
    laprf::SeatInfo s[kSlots];
    detect::SeatView* d = stateViews;   // one request at a time (as race::View below)
    bool have;
    detect::Common dCommon;
    portENTER_CRITICAL(&lock);
    memcpy(s, seats, sizeof s);
    if (d) memcpy(d, views, kSlots * sizeof *d);
    dCommon = common;
    have = published;
    portEXIT_CRITICAL(&lock);
    uint8_t raceState;
    uint32_t startMs;
    race::snapshot(&raceState, &startMs);
    uint8_t on = 0;
    for (unsigned i = 0; i < kSlots; ++i)
        if (s[i].enabled) on |= (uint8_t)(1u << i);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    Chunks out(req);
    uint16_t boot = c5lt::bootId();
    // scanning: whether the 5.8 GHz receiver really scans, so a fault never
    // looks live. safe_mode: the start before failed, so nothing scans and
    // there is no LoRa.
    out.add("{\"via\":\"timer\",\"run\":%u,\"link\":null,\"scan\":\"%s\",\"scanning\":%s,\"safe_mode\":%s,", boot,
            timing::scanStateName(), timing::scanning() ? "true" : "false", c5lt::safeMode() ? "true" : "false");
    int64_t nowUs = esp_timer_get_time(), utcMs;
    out.add("\"timer\":{\"boot\":%u,\"race\":%u,\"now\":%lu,\"start\":%lu,", boot, raceState,
            (unsigned long)(nowUs / 1000), (unsigned long)startMs);
    if (utcNow(nowUs, &utcMs)) out.add("\"utc\":%lld,\"utc_from\":%s,", (long long)utcMs, walltime::fromJson(wall->from()));
    else out.add("\"utc\":null,\"utc_from\":null,");
    out.add("\"laprf\":{\"client\":%s,\"race\":%u},", laprftcp::clientConnected() ? "true" : "false",
            race::lapRFRace());
    {
        hw::Power p;
        power::snapshot(p);
        out.add("\"power\":");
        char* at = out.reserve(hw::kPartCap);
        size_t n = at ? hw::formatPower(p, at, hw::kPartCap) : 0;
        if (n) out.wrote(n);
        else out.add("null");
        hw::Gps g;
        gps::snapshot(g);
        out.add(",\"gps\":");
        at = out.reserve(hw::kPartCap);
        n = at ? hw::formatGps(hw::brief(g), at, hw::kPartCap) : 0;
        if (n) out.wrote(n);
        else out.add("null");
        out.add(",");
    }
    if (have) {
        out.add("\"seats\":%u,\"levels\":[", on);
        for (unsigned i = 0; i < kSlots; ++i) out.add("%s%u", i ? "," : "", s[i].rssi);
        out.add("]},\"slots\":[");
        for (unsigned i = 0; i < kSlots; ++i)
            out.add("%s{\"on\":%s,\"mhz\":%u,\"t\":%.0f}", i ? "," : "", s[i].enabled ? "true" : "false",
                    s[i].frequency, (double)s[i].threshold);
        out.add("],");
        if (d) addDetect(out, dCommon, d);
        else out.add("\"detect\":null,");
    } else {
        out.add("\"seats\":null,\"levels\":null},\"slots\":null,\"detect\":null,");
    }
    {
        out.add("\"find\":");
        char* at = out.reserve(find::kJsonCap);
        out.wrote(at ? find::json(timing::channelFound(), at, find::kJsonCap) : 0);
        out.add(",\"air\":");
        const who::View v = timing::whoFlies();
        if (v.works) out.add("{\"on\":%s,\"heard\":[", v.on ? "true" : "false");
        for (unsigned i = 0; i < v.count; ++i) {
            if (i) out.add(",");
            at = out.reserve(who::kJsonCap);
            out.wrote(at ? who::json(v.items[i], at, who::kJsonCap) : 0);
        }
        out.add(v.works ? "]}," : "null,");
    }
    {
        static race::View v;   // too big for the server task's stack; one request at a time
        race::view(v);
        out.add("\"race\":{");
        char* at = out.reserve(racejson::kPartCap);
        size_t n = at ? racejson::state(v.id, v.state, v.nextMs, at, racejson::kPartCap) : 0;
        out.wrote(n);
        out.add(",\"format\":");
        at = out.reserve(racejson::kPartCap);
        n = at ? racejson::format(v.format, at, racejson::kPartCap) : 0;
        out.wrote(n);
        out.add(",\"rounds\":[");
        for (unsigned i = 0; i < v.count; ++i) {
            if (i) out.add(",");
            at = out.reserve(racejson::kPartCap);
            n = at ? racejson::round(v.rounds[i], at, racejson::kPartCap) : 0;
            out.wrote(n);
        }
        out.add("]},");
    }
    out.add("\"cmd\":{\"pending\":0,\"failed\":0,\"error\":null},\"passes\":[");
    Pass list[kPassesPerAnswer];
    unsigned count = 0;
    uint32_t last = since < 0 ? 0 : (uint32_t)since;
    portENTER_CRITICAL(&lock);
    if (passes) {
        uint32_t first = last + 1, oldest = nextPassId > kPasses ? nextPassId - kPasses : 1;
        if (first < oldest) first = oldest;
        for (uint32_t id = first; id < nextPassId && count < kPassesPerAnswer; ++id) list[count++] = passes[id % kPasses];
        if (count) last = list[count - 1].id;
        else if (last >= nextPassId) last = nextPassId - 1;   // a page from an earlier start
    }
    portEXIT_CRITICAL(&lock);
    for (unsigned i = 0; i < count; ++i)
        out.add("%s{\"n\":%lu,\"boot\":%u,\"id\":%lu,\"seat\":%u,\"ms\":%lu,\"peak\":%u%s}",
                i ? "," : "", (unsigned long)list[i].id, boot, (unsigned long)list[i].id, list[i].slot,
                (unsigned long)list[i].atMs, laprf::levelOf(list[i].peak), list[i].peak & laprf::kDoubt ? ",\"doubt\":1" : "");
    out.add("],\"next\":%lu}", (unsigned long)last);
    return out.finish();
}

// GET /api/timer: the timer's own settings.
esp_err_t timerSettings(httpd_req_t* req) {
    uint32_t minLap;
    uint16_t drop;
    portENTER_CRITICAL(&lock);
    minLap = minimumLapMs;
    drop = common.drop;
    portEXIT_CRITICAL(&lock);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    Chunks out(req);
    char host[netname::kMaxName + 1];
    netname::get(host);   // a-z, 0-9 and '-' only: safe in JSON
    out.add("{\"name\":\"%s\",\"min_lap_ms\":%lu,\"drop\":%u,", host, (unsigned long)minLap, (unsigned)drop);
    leds::Settings l = leds::get();
    out.add("\"leds\":{\"brightness\":%u,\"idle\":\"#%02x%02x%02x\",\"flashMs\":%u,\"beep\":%s,\"pilot\":[",
            l.brightness, l.idle[0], l.idle[1], l.idle[2], l.flashMs, l.beep ? "true" : "false");
    for (int i = 0; i < leds::kPilots; ++i)
        out.add("%s\"#%02x%02x%02x\"", i ? "," : "", l.pilot[i][0], l.pilot[i][1], l.pilot[i][2]);
    out.add("]}}");
    return out.finish();
}

// Seat 1-8; a checked frequency and threshold, gain -1 unchanged.
bool slotFrame(unsigned slot, bool on, uint16_t f, uint16_t t, int g) {
    uint8_t frame[sizeof(Command::bytes)];
    bool ok = queueFrame(frame, laprf::rfSetupFrame((uint8_t)slot, on, f, (float)t, g, frame, sizeof frame));
    ESP_LOGW(kTag, "slot %u: %s %u MHz threshold %u%s", slot, on ? "on" : "off", f, t, ok ? "" : " (not queued)");
    return ok;
}

// POST /api/cmd: cmd=start[&delay=ms][&final=1&laps=1-50][&by=] (without
// delay the format's random delay; not after by, race_json.h) |
// cmd=stop[&start=] (of the round it is for, race_json.h) |
// cmd=format&... (race_json.h) | cmd=session (forgets the rounds) |
// cmd=slot&seat=0-7&on=0|1&mhz=&t=[&g=0-89], checked as a base station's
// seat command is (gate::setSlotArgs) | cmd=power[&charge=0|1][&max_ma=]
// [&full_mv=], what is left out unchanged | cmd=poweroff, on battery only |
// cmd=saving[&rest=0|1][&rest_min=][&looks_per_s=][&eth_off=0|1]
// [&gps_sleep=0|1], what is left out unchanged |
// cmd=detect&... | cmd=calibrate&... (detect_json.h) | cmd=find&on=0|1 |
// cmd=listen&on=0|1 (who_flies.h)
// (channel_finder.h; on not while a race runs) | cmd=restart. A
// calibration, another detection mode or a restart not while a race runs.

// The seats that are on, as last published; 0 before then.
uint8_t seatsOn() {
    uint8_t on = 0;
    portENTER_CRITICAL(&lock);
    for (unsigned i = 0; i < kSlots; ++i)
        if (published && seats[i].enabled) on |= (uint8_t)(1u << i);
    portEXIT_CRITICAL(&lock);
    return on;
}

esp_err_t cmd(httpd_req_t* req) {
    char form[160], name[12];
    if (!body(req, form, sizeof form) || httpd_query_key_value(form, "cmd", name, sizeof name) != ESP_OK)
        return replyOk(req, false, "need cmd");
    if (!strcmp(name, "start")) {
        long delay = -1, final = 0, laps = 0;
        if (intField(form, "delay", &delay) && (delay < 0 || delay > (long)racelogic::kMaxDelayMs))
            return replyOk(req, false, "delay must be 0-60000 ms");
        intField(form, "final", &final);
        if (final && (!intField(form, "laps", &laps) || laps < 1 || laps > 50))
            return replyOk(req, false, "a final needs laps 1-50");
        uint32_t left;
        const char* why = racejson::startBy(form, (uint32_t)(esp_timer_get_time() / 1000), &left);
        if (!why) why = race::start((int32_t)delay, final != 0, (uint8_t)laps);
        return replyOk(req, !why, why);
    }
    if (!strcmp(name, "format")) {
        racelogic::Format f = race::format();
        const char* why = racejson::fromForm(form, f);
        if (!why && !race::setFormat(f)) why = "not while a round is staged or runs";
        return replyOk(req, !why, why);
    }
    if (!strcmp(name, "session")) return replyOk(req, race::clear(), "not while a round is staged or runs");
    if (!strcmp(name, "stop")) {
        uint32_t start;
        bool ok = race::stop(racejson::stopStart(form, &start) ? &start : nullptr);
        return replyOk(req, ok, ok ? "" : racejson::kAnotherRound);
    }
    if (!strcmp(name, "power")) {
        hw::PowerSettings ps = power::getSettings();
        long v;
        if (intField(form, "charge", &v)) ps.charge = v != 0;
        if (intField(form, "max_ma", &v)) ps.maxMa = (uint16_t)(v < 0 ? 0 : v > 65535 ? 65535 : v);
        if (intField(form, "full_mv", &v)) ps.fullMv = (uint16_t)(v < 0 ? 0 : v > 65535 ? 65535 : v);
        return replyOk(req, power::setSettings(ps), powerlogic::kSettingsRange);
    }
    if (!strcmp(name, "poweroff")) return replyOk(req, power::turnOff(), "not on battery");
    if (!strcmp(name, "restart")) {
        const char* why = c5lt::restartSoon();
        return replyOk(req, !why, why);
    }
    if (!strcmp(name, "saving")) {
        hw::SavingSettings v = saving::get();
        long n;
        if (intField(form, "rest", &n)) v.rest = n != 0;
        if (intField(form, "rest_min", &n)) v.restMin = (uint16_t)(n < 0 ? 0 : n > 65535 ? 65535 : n);
        if (intField(form, "looks_per_s", &n)) v.looksPerS = (uint8_t)(n < 0 ? 0 : n > 255 ? 255 : n);
        if (intField(form, "eth_off", &n)) v.ethOff = n != 0;
        if (intField(form, "gps_sleep", &n)) v.gpsSleep = n != 0;
        return replyOk(req, saving::set(v), saving::kRange);
    }
    if (!strcmp(name, "detect") || !strcmp(name, "calibrate")) {
        detect::Change c;
        const char* why = !strcmp(name, "detect") ? detectjson::changeFromForm(form, &c)
                                                  : detectjson::calibrationFromForm(form, detectMode(), seatsOn(), &c);
        if (!why && c.notInRace()) why = race::underWay();
        if (why) return replyOk(req, false, why);
        return replyOk(req, queueChange(c), "busy, try again");
    }
    if (!strcmp(name, "find")) {
        bool on;
        const char* why = find::fromForm(form, &on);
        if (!why && on) why = race::underWay();
        if (!why) timing::findChannel(on);
        return replyOk(req, !why, why);
    }
    if (!strcmp(name, "listen")) {
        bool on;
        const char* why = find::fromForm(form, &on);
        if (!why && !timing::whoFlies().works) why = "the timer has no memory to listen for who flies";
        if (!why) timing::listen(on);
        return replyOk(req, !why, why);
    }
    if (strcmp(name, "slot")) return replyOk(req, false, "unknown cmd");
    long seat, on, mhz, t, g = 255;
    if (!intField(form, "seat", &seat) || !intField(form, "on", &on) || !intField(form, "mhz", &mhz) ||
        !intField(form, "t", &t))
        return replyOk(req, false, "need seat, on, mhz and t");
    intField(form, "g", &g);
    gate::Poll q;
    q.cmd = gate::kCmdSetSlot;
    const uint8_t args[7] = {(uint8_t)seat, (uint8_t)on, (uint8_t)mhz, (uint8_t)(mhz >> 8),
                             (uint8_t)t, (uint8_t)(t >> 8), (uint8_t)g};
    memcpy(q.args, args, sizeof args);
    q.argLen = sizeof args;
    gate::SetSlot a;
    bool inRange = seat >= 0 && seat < (long)kSlots && (on == 0 || on == 1) && mhz >= 0 && mhz <= 0xFFFF && t >= 0 &&
                   t <= 0xFFFF && g >= 0 && g <= 255;
    if (!inRange || !gate::setSlotArgs(q, a)) return replyOk(req, false, "value out of range");
    return replyOk(req, queueSlot(a.seat, a.on, a.mhz, a.threshold, a.gain), "busy, try again");
}

// Saves the RF settings like LiveTime's Save.
bool saveFrame() {
    uint8_t frame[sizeof(Command::bytes)];
    bool ok = queueFrame(frame, laprf::saveFrame(frame, sizeof frame));
    ESP_LOGW(kTag, "save requested");
    return ok;
}

// drop=wire units: Manual's passes end this far below their start (as
// cmd=detect&drop=). Saved at once.
esp_err_t setPassEnd(httpd_req_t* req) {
    char form[48];
    long drop;
    if (!body(req, form, sizeof form) || !intField(form, "drop", &drop))
        return replyOk(req, false, "need drop");
    if (drop < detect::kMinDrop || drop > detect::kMaxDrop) return replyOk(req, false, "value out of range");
    detect::Change c = {};
    c.seat = -1;
    c.has = detect::Change::kDrop;
    c.drop = (uint16_t)drop;
    return replyOk(req, queueChange(c), "busy, try again");
}

// name=<network name>: the timer answers at <name>.local.
esp_err_t setName(httpd_req_t* req) {
    char form[96], v[netname::kMaxName + 2];
    if (!body(req, form, sizeof form) || httpd_query_key_value(form, "name", v, sizeof v) != ESP_OK)
        return replyOk(req, false, "need name (1-32 letters, digits or -)");
    return replyOk(req, netname::set(v), "use 1-32 letters, digits or -, not starting or ending with -");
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

// GET /api/laps: how the saving of laps goes; with ?before=<place> (0: the
// newest) also those saved, from every start, the newest first (lap_json.h).
// They are history: never a pass of /api/state, which the page calls out.
// While a friend uses the timer, neither this nor clearing them: they are its owner's.
const char* const kGuestLaps = "a friend uses it: what it has saved is its owner's";

esp_err_t savedLaps(httpd_req_t* req) {
    if (lora::guest()) return replyOk(req, false, kGuestLaps);
    char query[32], out[lapjson::kPartCap];
    long before = -1;
    if (httpd_req_get_url_query_str(req, query, sizeof query) == ESP_OK) intField(query, "before", &before);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    Chunks to(req);
    lapjson::saved(laplog::saved(), out, sizeof out);
    to.add("{\"saved\":%s", out);
    if (before >= 0) {
        laps::Place at = (laps::Place)before;
        laps::Record r;
        to.add(",\"laps\":[");
        unsigned n = 0;
        int got = 1;
        for (; n < kPassesPerAnswer && (got = laplog::before(&at, &r)) > 0; ++n) {
            lapjson::record(at, r, out, sizeof out);
            to.add("%s%s", n ? "," : "", out);
        }
        if (got < 0) return ESP_FAIL;   // the connection closes: the page sees an error
        to.add("],\"more\":%s", n == kPassesPerAnswer ? "true" : "false");
    }
    to.add("}");
    return to.finish();
}

// clear=<newest, as GET told it>: forgets all up to that one, so not those
// that came since. They are never given out again; `clearing` in GET says so
// until the last is overwritten.
esp_err_t clearLaps(httpd_req_t* req) {
    char form[24];
    long clear = 0;
    if (!body(req, form, sizeof form) || !intField(form, "clear", &clear) || clear < 1) return replyOk(req, false, "need clear=<newest>");
    const char* why = lora::guest() ? kGuestLaps : race::underWay();
    if (!why && !laplog::saved().works) why = "laps are not saved on this timer now";
    if (!why) laplog::clear((laps::Place)clear);
    return replyOk(req, !why, why);
}

// GET /api/modes: how the timer spent its time (mode_json.h).
esp_err_t savedModes(httpd_req_t* req) {
    if (lora::guest()) return replyOk(req, false, kGuestLaps);
    char query[32];
    long before = -1;
    if (httpd_req_get_url_query_str(req, query, sizeof query) == ESP_OK) intField(query, "before", &before);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    struct To : modejson::Out {
        explicit To(httpd_req_t* r) : chunks(r) {}
        void add(const char* text) override { chunks.add("%s", text); }
        Chunks chunks;
    } to(req);
    if (!modelog::answer(before, to)) return ESP_FAIL;   // the connection closes: the page sees an error
    return to.chunks.finish();
}

esp_err_t testLeds(httpd_req_t* req) {
    leds::test();
    return replyOk(req, true, "");
}

}  // namespace

void begin() {
    // In LP RAM when it has room: none of this feeds DMA, and the main
    // SRAM's DMA-capable heap is what Ethernet runs short of.
    struct Memory {
        Pass passes[kPasses];
        StaticQueue_t queue;
        uint8_t commands[kCommands * sizeof(Command)];
        StaticQueue_t changeQueue;
        uint8_t changes[kChanges * sizeof(detect::Change)];
        detect::SeatView views[kSlots], stateViews[kSlots];
        walltime::Clock wall;
    };
    Memory* m = (Memory*)heap_caps_calloc_prefer(1, sizeof(Memory), 2, MALLOC_CAP_RTCRAM, MALLOC_CAP_8BIT);
    if (m) {
        passes = m->passes;
        wall = new (&m->wall) walltime::Clock;
        commands = xQueueCreateStatic(kCommands, sizeof(Command), m->commands, &m->queue);
        changes = xQueueCreateStatic(kChanges, sizeof(detect::Change), m->changes, &m->changeQueue);
        views = m->views;
        stateViews = m->stateViews;
    } else {
        ESP_LOGE(kTag, "no memory for passes and settings");
    }
}

void addHandlers(httpd_handle_t server) {
    webhandler::add(server, "/", HTTP_GET, page);
    webhandler::add(server, "/api/state", HTTP_GET, state);
    webhandler::add(server, "/api/cmd", HTTP_POST, cmd);
    webhandler::add(server, "/api/time", HTTP_GET, timeOfDay);
    webhandler::add(server, "/api/time", HTTP_POST, timeOfDay);
    webhandler::add(server, "/api/timer", HTTP_GET, timerSettings);
    webhandler::add(server, "/api/passend", HTTP_POST, setPassEnd);
    webhandler::add(server, "/api/name", HTTP_POST, setName);
    webhandler::add(server, "/api/leds", HTTP_POST, setLeds);
    webhandler::add(server, "/api/leds/test", HTTP_POST, testLeds);
    hwapi::registerHandlers(server);   // eth.cpp's max_uri_handlers must leave room
    ledlab::registerHandlers(server);
    pairapi::registerHandlers(server);
    webhandler::add(server, "/api/laps", HTTP_GET, savedLaps);
    webhandler::add(server, "/api/laps", HTTP_POST, clearLaps);
    webhandler::add(server, "/api/modes", HTTP_GET, savedModes);
}

// ---- scan task side ----

void publish(const laprf::Core& core, const detect::Detector& detector, uint64_t nowUs) {
    static uint64_t next = 0;
    // Read by the scan task only, which writes them.
    bool changed = framesDrained != framesShown || changesDrained != changesShown || changedDetect;
    if (nowUs < next && !changed) return;
    next = nowUs + 100000;
    changedDetect = false;
    laprf::SeatInfo s[kSlots];
    for (unsigned i = 0; i < kSlots; ++i) s[i] = core.seatInfo(i);
    portENTER_CRITICAL(&lock);
    memcpy(seats, s, sizeof s);
    // Straight into the shared copy: a view is a few dozen bytes of
    // arithmetic, short enough for the lock.
    for (unsigned i = 0; views && i < kSlots; ++i) views[i] = detector.view(i);
    minimumLapMs = core.minimumLapMs();
    common = detector.common();
    published = true;
    framesShown = framesDrained;
    changesShown = changesDrained;
    portEXIT_CRITICAL(&lock);
}

// The pass finder's changes. True if there were any.
static bool drainChanges(detect::Detector& detector, uint64_t nowUs) {
    bool any = false;
    detect::Change change;
    while (changes && xQueueReceive(changes, &change, 0) == pdTRUE) {
        // The page's handler checked the ranges: a refusal here is a defect.
        // A race may have started since.
        const char* why = change.notInRace() ? race::underWay() : nullptr;
        if (why) ESP_LOGW(kTag, "pass detection not changed: %s", why);
        else if (!detector.apply(change, nowUs)) ESP_LOGE(kTag, "pass detection change refused (seat %d)", change.seat);
        else if (change.calibrate) ESP_LOGW(kTag, "calibrate seats 0x%02x: step %d", change.seats, (int)change.step);
        ++changesDrained;
        changedDetect = true;
        any = true;
    }
    return any;
}

bool drain(laprf::Core& core, detect::Detector& detector, uint64_t nowUs) {
    bool any = false;
    Command c;
    while (commands && xQueueReceive(commands, &c, 0) == pdTRUE) {
        if (c.size) {
            core.injectFrame(c.bytes, c.size, nowUs);
        } else {
            drainChanges(detector, nowUs);   // whoever had the timer until now made them
            // The seats first: other channels make the finder forget.
            core.guest(c.bytes[0], nowUs);
            detector.guest(c.bytes[0]);
            changedDetect = true;
        }
        ++framesDrained;
        any = true;
    }
    return drainChanges(detector, nowUs) || any;
}

bool seatSnapshot(laprf::SeatInfo out[laprf::kSeats], bool* current) {
    portENTER_CRITICAL(&lock);
    memcpy(out, seats, sizeof seats);
    bool have = published;
    *current = framesShown == framesQueued.load();
    portEXIT_CRITICAL(&lock);
    return have;
}

detect::Mode detectMode() {
    portENTER_CRITICAL(&lock);
    const detect::Mode m = changesShown == changesQueued.load() ? common.mode : modeAsked;
    portEXIT_CRITICAL(&lock);
    return m;
}

bool detectSnapshot(detect::Common* c, detect::SeatView (&out)[laprf::kSeats], bool* current) {
    portENTER_CRITICAL(&lock);
    bool have = published && views;
    if (have) memcpy(out, views, sizeof out);
    *c = common;
    *current = changesShown == changesQueued.load();
    portEXIT_CRITICAL(&lock);
    return have;
}

bool queueChange(const detect::Change& c) {
    if (!changes || xQueueSend(changes, &c, pdMS_TO_TICKS(100)) != pdTRUE) return false;
    portENTER_CRITICAL(&lock);
    if (changesShown == changesQueued.load()) modeAsked = common.mode;
    if (!c.calibrate && (c.has & detect::Change::kMode)) modeAsked = c.mode;
    ++changesQueued;
    portEXIT_CRITICAL(&lock);
    return true;
}

bool queueSlot(unsigned seat0Based, bool on, uint16_t mhz, uint16_t threshold, int gain) {
    return seat0Based < kSlots && slotFrame(seat0Based + 1, on, mhz, threshold, gain) && saveFrame();
}

bool queueGuest(bool on) {
    Command c = {};
    c.bytes[0] = on;
    return queueCommand(c);
}

void pass(uint8_t slot, uint64_t peakMonoUs, uint16_t peak) {
    if (slot >= kSlots) return;
    portENTER_CRITICAL(&lock);
    if (passes) {
        Pass& p = passes[nextPassId % kPasses];
        p.id = nextPassId++;
        p.slot = slot;
        p.atMs = (uint32_t)(peakMonoUs / 1000);
        p.peak = peak;
    }
    portEXIT_CRITICAL(&lock);
    leds::pass(slot);
}

}  // namespace webui
