// The 17 WS2812B LEDs (RMT, GPIO3) and the buzzer (LEDC, GPIO12). What they
// show (idle colour, pass flash, race start and stop, errors, self-test) is
// decided in signals.cpp, how bright by daylight in daylight.cpp; this task
// gathers the state for it (network, LoRa base station, power) and sends
// it out. Settings come from the web page and are kept in NVS
// ("c5ui"/"leds").
#include "leds.h"

#include <new>
#include <string.h>

#include "board.h"
#include "c5lt.h"
#include "daylight.h"
#include "direct_dhcp.h"
#include "driver/ledc.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "gps.h"
#include "hwapi.h"
#include "lora.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "power.h"
#include "signals.h"

namespace leds {
namespace {

const char* kTag = "leds";
constexpr uint8_t kVersion = 1;
// A cable in this long without an address is an error: longer than the timer
// waits before it serves addresses itself on a direct cable.
constexpr uint32_t kNoAddressMs = (uint32_t)(directdhcp::kNoDhcpUs / 1000) + 5000;
// A base station polls every 2 s while idle (lora.cpp), faster in a race:
// silent this long after it was heard, it is lost.
constexpr uint32_t kBaseLostMs = 10000;
static_assert(board::kLedCount == sig::kLeds, "signals.h draws for this many LEDs");

// Queue entries: a pass slot (0-7), or one of these.
enum : uint8_t {
    kRace = 0xE0,   // | state (0-2)
    kTestTones = 0xF0,
    kTestWalk = 0xF1,
    kLab = 0xFC,     // the lab frame in labNext
    kLabOff = 0xFD,
    kWake = 0xFE,    // draw now: the lights mode changed
    kFlash = 0xFF,   // test(): a pass flash in the first pilot's colour
};

rmt_channel_handle_t channel;
rmt_encoder_handle_t encoder;
QueueHandle_t events;
Settings current;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
volatile bool radioFault = false;
volatile sig::Lights lights = sig::Lights::All;
LabStatus labShown;   // under lock
bool beepReady = false;

// In LP RAM when it has room: the RMT encoder reads the pixels with the CPU,
// not DMA.
struct State {
    sig::Player player;
    sig::Lab labNext;   // under lock: from lab() to the task
    sig::Frame frame;
    sig::Smoother smooth;
    uint8_t pixels[3 * sig::kLeds];   // as last sent
    uint16_t toneHz;
};
State* st;

void send(const uint8_t* grb) {
    rmt_transmit_config_t cfg = {};
    if (rmt_transmit(channel, encoder, grb, 3 * sig::kLeds, &cfg) == ESP_OK) rmt_tx_wait_all_done(channel, 50);
}

// The RMT channel for the LED data, set up once.
bool rmtUp() {
    if (channel) return true;
    rmt_tx_channel_config_t tx = {};
    tx.gpio_num = (gpio_num_t)board::kLedData;
    tx.clk_src = RMT_CLK_SRC_DEFAULT;
    tx.resolution_hz = 10 * 1000 * 1000;
    // All four RMT memory blocks (nothing else uses the RMT). A frame is 408
    // symbols, so the interrupt refills half the memory as it goes; a late
    // refill is a reset mid-frame to the LEDs, and they light wrong ones.
    // With one block it had about 30 us for each refill, now about 120 us.
    tx.mem_block_symbols = 4 * 48;
    tx.trans_queue_depth = 1;
    rmt_bytes_encoder_config_t bytes = {};
    bytes.bit0.level0 = 1;
    bytes.bit0.duration0 = 3;
    bytes.bit0.level1 = 0;
    bytes.bit0.duration1 = 9;
    bytes.bit1.level0 = 1;
    bytes.bit1.duration0 = 8;
    bytes.bit1.level1 = 0;
    bytes.bit1.duration1 = 5;
    bytes.flags.msb_first = 1;
    rmt_channel_handle_t c = nullptr;
    if (rmt_new_tx_channel(&tx, &c) != ESP_OK || rmt_new_bytes_encoder(&bytes, &encoder) != ESP_OK ||
        rmt_enable(c) != ESP_OK) {
        ESP_LOGE(kTag, "RMT for the LEDs failed");
        if (encoder) rmt_del_encoder(encoder);
        if (c) rmt_del_channel(c);   // disabled: enabling is the last step
        encoder = nullptr;
        return false;
    }
    channel = c;
    return true;
}

void tone(uint16_t hz) {
    if (!beepReady) return;
    if (hz) ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, hz);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, hz ? 512 : 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

Settings snapshot() {
    portENTER_CRITICAL(&lock);
    Settings s = current;
    portEXIT_CRITICAL(&lock);
    return s;
}

uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

// The charger starts charging a second or two after outside power comes, and
// until then reports not charging: shown as is, that would put the white
// "not charging" gauge between the dark ring and the green one. So for this
// long after outside power comes, not charging with charging on is shown
// as charging.
constexpr uint32_t kChargeStartMs = 6000;
// At start the LEDs wait this long at most for the power source.
constexpr uint32_t kSourceWaitMs = 3000;

bool outside(const hw::Power& p) { return p.source == hw::Source::Poe || p.source == hw::Source::Usb; }

// The charge gauge: on outside power with a battery fitted (or charging).
// starting: outside power came less than kChargeStartMs ago.
sig::Charge chargeShown(const hw::Power& p, bool starting) {
    if (!outside(p)) return sig::Charge::None;
    bool charging = p.charge == hw::Charge::Pre || p.charge == hw::Charge::Fast;
    if (!charging && !(p.battery.known && p.battery.value)) return sig::Charge::None;
    if (p.cold) return sig::Charge::Cold;
    if (p.hot) return sig::Charge::Hot;
    switch (p.charge) {
        case hw::Charge::Pre: return sig::Charge::Pre;
        case hw::Charge::Fast: return sig::Charge::Charging;
        case hw::Charge::Done: return sig::Charge::Full;
        default: return starting && p.settings.charge ? sig::Charge::Charging : sig::Charge::Paused;
    }
}

// The sun's elevation, from the GPS time and the last fix's position (kept
// when the fix goes), worked out once a minute. False while either is unknown.
bool sun(uint32_t now, float* elevationDeg) {
    static uint32_t atMs;
    static bool tried, known, havePosition;
    static float lat, lon, elevation;
    if (tried && now - atMs < 60000) {
        *elevationDeg = elevation;
        return known;
    }
    tried = true, atMs = now;
    hw::Gps g;
    gps::snapshot(g);
    if (g.latDeg.known && g.lonDeg.known) havePosition = true, lat = g.latDeg.value, lon = g.lonDeg.value;
    int64_t utc;
    known = havePosition && daylight::parseUtc(g.utc, &utc);
    if (known) elevation = daylight::sunElevationDeg(utc, lat, lon);
    *elevationDeg = elevation;
    return known;
}

// True if a base station has polled this timer since boot and then has not
// for kBaseLostMs. Looked at once a second: the LoRa task holds its lock
// while it serves the radio.
bool baseLost(uint32_t now) {
    static uint32_t checkedMs, heardMs, polls;
    static bool checked;
    if (!checked || now - checkedMs >= 1000) {
        checked = true, checkedMs = now;
        hw::Lora l;
        lora::snapshot(l);
        if (l.gatePolls != polls) polls = l.gatePolls, heardMs = now;
    }
    return polls && now - heardMs >= kBaseLostMs;
}

void handle(uint8_t e, uint32_t now) {
    if (e < kPilots) st->player.pass(e, now);
    else if (e == kFlash) st->player.pass(0, now);
    else if (e == kTestTones) st->player.selfTestBuzzer(now);
    else if (e == kTestWalk) st->player.selfTestLeds(now);
    else if ((e & 0xF0) == kRace) st->player.raceState(e & 0x0F, now);
    else if (e == kLabOff) st->player.labOff();
    else if (e == kLab) {
        sig::Lab l;
        portENTER_CRITICAL(&lock);
        l = st->labNext;
        portEXIT_CRITICAL(&lock);
        st->player.lab(l, now);
    }
}

void task(void*) {
    bool wasOnline = false, wasLinked = false;
    uint32_t sentMs = 0, linkedMs = 0, outsideMs = 0;
    bool hot = false, wasOutside = false;
    // Dark until the power source is known (or this long), so the first
    // light is the right one, and fades in.
    const uint32_t startMs = nowMs();
    bool started = false;
    st->player.hold();
    for (;;) {
        Settings s = snapshot();
        sig::Look look;
        look.brightness = s.brightness;
        memcpy(look.idle, s.idle, sizeof look.idle);
        look.pilot = s.pilot;
        look.pilots = kPilots;
        look.flashMs = s.flashMs;
        look.beep = s.beep;
        sig::Status status;
        uint32_t now = nowMs();
        bool online = eth::online();
        int speed, drops;
        uint32_t ip;
        bool direct;
        bool linked = eth::linkInfo(&speed, &ip, &direct, &drops);
        if (linked && !wasLinked) linkedMs = now;
        wasLinked = linked;
        status.offline = linked && !online && now - linkedMs >= kNoAddressMs;
        status.radioFault = radioFault;
        status.baseLost = !online && baseLost(now);
        hw::Power p;
        power::snapshot(p);
        if (!started && (p.source != hw::Source::Unknown || now - startMs >= kSourceWaitMs)) {
            st->player.fadeIn(now);
            started = true;
        }
        float elevation;
        bool sunKnown = sun(now, &elevation);
        look.maxLevel = (uint8_t)daylight::maxLevel(p.source == hw::Source::Poe, sunKnown, elevation);
        look.budgetMa = p.source == hw::Source::Poe ? sig::kBudgetMaPoe : sig::kBudgetMa;
        if (st->player.labOn(now) && p.tempC.known && p.tempC.value >= kLabHotC) {
            ESP_LOGW(kTag, "lab ended: the timer is at %.0f C", p.tempC.value);
            st->player.labOff();
            hot = true;
        }
        status.lowBattery = p.low;
        status.turningOff = p.turningOff;
        if (outside(p) && !wasOutside) outsideMs = now;
        wasOutside = outside(p);
        status.battery = !wasOutside;
        status.charge = chargeShown(p, now - outsideMs < kChargeStartMs);
        status.batPct = p.batPct.known ? (int8_t)p.batPct.value : -1;
        status.lights = lights;
        if (online && !wasOnline) st->player.ready(now);   // each time the network comes (back)
        wasOnline = online;

        uint32_t waitMs = st->player.render(now, look, status, st->frame);
        if (st->smooth.apply(st->frame, now) && waitMs > sig::kFrameMs) waitMs = sig::kFrameMs;
        LabStatus ls;
        ls.on = st->player.labOn(now);
        if (ls.on) hot = false;
        ls.hot = hot;
        ls.limited = st->frame.limited;
        ls.estMa = sig::estimateMa(st->frame);
        ls.budgetMa = look.budgetMa;
        ls.leftS = st->player.labLeftMs(now) / 1000;
        portENTER_CRITICAL(&lock);
        ls.level = st->labNext.level;
        labShown = ls;
        portEXIT_CRITICAL(&lock);
        // Sent on a change, and once a second in case a glitch on the
        // data line left a wrong colour.
        if (memcmp(st->frame.grb, st->pixels, sizeof st->pixels) || now - sentMs >= 1000) {
            memcpy(st->pixels, st->frame.grb, sizeof st->pixels);
            send(st->pixels);
            sentMs = now;
        }
        if (st->frame.toneHz != st->toneHz) {
            st->toneHz = st->frame.toneHz;
            tone(st->toneHz);
        }
        uint8_t e;
        if (xQueueReceive(events, &e, pdMS_TO_TICKS(waitMs)) == pdTRUE) handle(e, nowMs());
    }
}

void post(uint8_t e) {
    if (events) xQueueSend(events, &e, 0);
}

void defaults(Settings& s) {
    static const uint8_t kPilotColours[kPilots][3] = {
        {255, 0, 0}, {0, 255, 0}, {0, 80, 255}, {255, 200, 0},
        {255, 0, 255}, {0, 255, 255}, {255, 100, 0}, {255, 255, 255}};
    s = Settings();
    s.brightness = 100;
    s.idle[0] = 0, s.idle[1] = 0, s.idle[2] = 255;
    memcpy(s.pilot, kPilotColours, sizeof s.pilot);
    s.flashMs = 400;
    s.beep = false;
}

struct Stored {
    uint8_t version;
    Settings settings;
};

}  // namespace

void dark() {
    static const uint8_t kDark[3 * sig::kLeds] = {};
    if (rmtUp()) send(kDark);
}

void begin() {
    void* mem = heap_caps_calloc_prefer(1, sizeof(State), 2, MALLOC_CAP_RTCRAM, MALLOC_CAP_8BIT);
    if (!mem) {
        ESP_LOGE(kTag, "no memory for the LEDs");
        return;
    }
    st = new (mem) State();
    defaults(current);
    nvs_handle_t h;
    if (nvs_flash_init() == ESP_OK && nvs_open("c5ui", NVS_READONLY, &h) == ESP_OK) {
        Stored stored;
        size_t size = sizeof stored;
        if (nvs_get_blob(h, "leds", &stored, &size) == ESP_OK && size == sizeof stored && stored.version == kVersion)
            current = stored.settings;
        nvs_close(h);
    }
    if (current.brightness > 100) current.brightness = 100;

    if (!rmtUp()) return;

    ledc_timer_config_t timer = {};
    timer.speed_mode = LEDC_LOW_SPEED_MODE;
    timer.duty_resolution = LEDC_TIMER_10_BIT;
    timer.timer_num = LEDC_TIMER_0;
    timer.freq_hz = 2700;
    timer.clk_cfg = LEDC_AUTO_CLK;
    ledc_channel_config_t ch = {};
    ch.gpio_num = board::kBuzzer;
    ch.speed_mode = LEDC_LOW_SPEED_MODE;
    ch.channel = LEDC_CHANNEL_0;
    ch.timer_sel = LEDC_TIMER_0;
    ch.duty = 0;
    beepReady = ledc_timer_config(&timer) == ESP_OK && ledc_channel_config(&ch) == ESP_OK;

    events = xQueueCreate(8, 1);
    if (!events || xTaskCreate(task, "leds", 2560, nullptr, c5lt::kTaskPriority, nullptr) != pdPASS) {
        ESP_LOGE(kTag, "no memory for the LED task");
        events = nullptr;
    }
}

void pass(uint8_t slot0Based) {
    if (slot0Based < kPilots) post(slot0Based);
}

void test() { post(kFlash); }

void raceState(uint8_t state) {
    if (state <= 2) post((uint8_t)(kRace | state));
}

void selfTestBuzzer() { post(kTestTones); }

void selfTestLeds() { post(kTestWalk); }

void setRadioFault(bool fault) { radioFault = fault; }

void setLights(Lights l) {
    lights = l;
    post(kWake);
}

void lab(const sig::Lab& l) {
    if (!st) return;
    portENTER_CRITICAL(&lock);
    st->labNext = l;
    portEXIT_CRITICAL(&lock);
    post(kLab);
}

void labOff() { post(kLabOff); }

LabStatus labStatus() {
    portENTER_CRITICAL(&lock);
    LabStatus s = labShown;
    portEXIT_CRITICAL(&lock);
    return s;
}

Settings get() { return snapshot(); }

bool set(const Settings& s, bool persist) {
    Settings v = s;
    if (v.brightness > 100) v.brightness = 100;
    if (v.flashMs < 50) v.flashMs = 50;
    if (v.flashMs > 3000) v.flashMs = 3000;
    portENTER_CRITICAL(&lock);
    current = v;
    portEXIT_CRITICAL(&lock);
    if (!persist) return true;
    nvs_handle_t h;
    if (nvs_open("c5ui", NVS_READWRITE, &h) != ESP_OK) return false;
    Stored stored = {kVersion, v};
    bool ok = nvs_set_blob(h, "leds", &stored, sizeof stored) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

}  // namespace leds
