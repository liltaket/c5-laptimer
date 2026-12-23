// The WS2812B LEDs (GPIO3) and the buzzer (LEDC, GPIO12). What they show is
// decided in signals.cpp, how bright by daylight in daylight.cpp; this task
// gathers the state for it (network, LoRa base station, power) and sends
// it out. Settings come from the web page and are kept in NVS
// ("c5ui"/"leds").
//
// The data line's samples (led_wire.h) go out of the parallel IO unit by DMA:
// once a frame has started, nothing the CPU does can stretch a bit in it.
#include "leds.h"

#include <new>
#include <string.h>

#include "board.h"
#include "c5lt.h"
#include "daylight.h"
#include "direct_dhcp.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/parlio_tx.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "gps.h"
#include "hwapi.h"
#include "led_wire.h"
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
    kStaged = 0xE8,   // a round starts at stagedMs
    kCalledOff = 0xE9,
    kLeave = 0xEA,    // fadeOut()
    kTestTones = 0xF0,
    kTestWalk = 0xF1,
    kLab = 0xFC,     // the lab frame in labNext
    kLabOff = 0xFD,
    kWake = 0xFE,    // look at the state now: the lights mode, an update or pairing changed
    kFlash = 0xFF,   // test(): a pass flash in the first channel's colour
};

parlio_tx_unit_handle_t line;
uint8_t* samples;   // of one frame, for the DMA
QueueHandle_t events;
Settings current;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
volatile bool radioFault = false;
volatile bool updating = false;
volatile sig::Lights lights = sig::Lights::All;
volatile bool showing = false;   // canShow()
sig::Pairing pairing = sig::Pairing::None;       // under lock, with its row
sig::RowColour pairingRow[sig::kRowColours];
LabStatus labShown;   // under lock
uint32_t stagedMs;    // under lock
bool beepReady = false;

// In LP RAM when it has room: only the CPU reads it.
struct State {
    sig::Player player;
    sig::Lab labNext;   // under lock: from lab() to the task
    sig::Frame frame;
    uint8_t pixels[3 * sig::kLeds];   // as last sent
    uint16_t toneHz;
};
State* st;

// While waiting for the power source or charger state, wipe any late power-on
// latch this often. When steady on outside power, send the frame again this
// often, twice each time (as after every change): a glitch on the data line,
// which has no level shifter, then shows for a few ms, and longer only if it
// strikes both.
constexpr uint32_t kBootDarkMs = 100;
constexpr uint32_t kRefreshMs = 500;
// The state is looked up this often, not for every frame.
constexpr uint32_t kLookMs = 100;

int64_t sentUs = 0;   // when the last frame started

bool send(const uint8_t* grb) {
    if (!line) return false;
    // The last frame out, and its colours latched, before samples changes.
    if (parlio_tx_unit_wait_all_done(line, 50) != ESP_OK) return false;
    constexpr int64_t kApartUs = ledwire::frameUs(sig::kLeds) + ledwire::kLatchUs;
    const int64_t since = esp_timer_get_time() - sentUs;
    if (sentUs && since < kApartUs) esp_rom_delay_us((uint32_t)(kApartUs - since));
    ledwire::encode(grb, 3 * sig::kLeds, samples);
    parlio_transmit_config_t cfg = {};
    cfg.idle_value = 0;
    if (parlio_tx_unit_transmit(line, samples, 8 * ledwire::bytes(sig::kLeds), &cfg) != ESP_OK) return false;
    sentUs = esp_timer_get_time();
    return true;
}

bool sendDark() {
    static const uint8_t kDark[3 * sig::kLeds] = {};
    return send(kDark);
}

// The LED data line, set up once.
bool lineUp() {
    if (line) return true;
    const gpio_num_t pin = (gpio_num_t)board::kLedData;
    // Low with a pull-down before the parallel IO unit takes the pin, so the
    // line stays low even if that fails.
    gpio_set_level(pin, 0);
    gpio_set_pull_mode(pin, GPIO_PULLDOWN_ONLY);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    constexpr size_t kBytes = ledwire::bytes(sig::kLeds);
    if (!samples) samples = (uint8_t*)heap_caps_aligned_calloc(4, 1, kBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    parlio_tx_unit_config_t tx = {};
    tx.clk_src = PARLIO_CLK_SRC_PLL_F240M;
    tx.clk_in_gpio_num = GPIO_NUM_NC;
    tx.output_clk_freq_hz = ledwire::kSampleHz;
    tx.data_width = 1;
    for (gpio_num_t& g : tx.data_gpio_nums) g = GPIO_NUM_NC;
    tx.data_gpio_nums[0] = pin;
    tx.clk_out_gpio_num = GPIO_NUM_NC;
    tx.valid_gpio_num = GPIO_NUM_NC;
    tx.trans_queue_depth = 1;
    tx.max_transfer_size = kBytes;
    tx.sample_edge = PARLIO_SAMPLE_EDGE_POS;
    tx.bit_pack_order = PARLIO_BIT_PACK_ORDER_MSB;
    parlio_tx_unit_handle_t unit = nullptr;
    esp_err_t e = samples ? parlio_new_tx_unit(&tx, &unit) : ESP_ERR_NO_MEM;
    if (e == ESP_OK) e = parlio_tx_unit_enable(unit);
    if (e != ESP_OK) {
        ESP_LOGE(kTag, "no data line for the LEDs: %s", esp_err_to_name(e));
        if (unit) parlio_del_tx_unit(unit);   // disabled: enabling is the last step
        return false;
    }
    gpio_set_pull_mode(pin, GPIO_PULLDOWN_ONLY);
    line = unit;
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

// The charger can take several seconds after outside power comes to start
// charging, and until then reports not charging: shown as is, that would put
// the white "not charging" gauge between the dark ring and the green one. So
// for this long after outside power comes, not charging with charging on is
// shown as charging.
constexpr uint32_t kChargeStartMs = 10000;
// At start (or when outside power comes) wait this long at most for the
// power source and charger state (two 2 s power polls), or up to
// kChargeWaitMs when charging is enabled and a battery above 3.9 V may just
// be waiting for the charger to start.
constexpr uint32_t kSourceWaitMs = 4000;
constexpr uint32_t kChargeWaitMs = 10000;

bool outside(const hw::Power& p) { return p.source == hw::Source::Poe || p.source == hw::Source::Usb; }

// Whether the LEDs and the buzzer have their 5 V: not on battery on this board
// revision.
bool powered(const hw::Power& p) { return outside(p); }

// The charge gauge: on outside power with a battery fitted (or charging).
// starting: outside power came less than kChargeStartMs ago.
sig::Charge chargeShown(const hw::Power& p, bool starting) {
    if (!outside(p)) return sig::Charge::None;
    bool charging = p.charge == hw::Charge::Pre || p.charge == hw::Charge::Fast;
    if (!charging && !(p.battery.known && p.battery.value)) return sig::Charge::None;
    if (p.cold || p.hot) return sig::Charge::Held;
    switch (p.charge) {
        case hw::Charge::Pre:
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
    else if (e >= kRace && e <= (kRace | 2)) st->player.raceState(e & 0x0F, now);
    else if (e == kStaged) {
        portENTER_CRITICAL(&lock);
        const uint32_t startMs = stagedMs;
        portEXIT_CRITICAL(&lock);
        st->player.raceStaged(startMs);
    } else if (e == kCalledOff) st->player.raceCalledOff(now);
    else if (e == kLeave) st->player.fadeOut(now);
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
    uint32_t sentMs = 0, linkedMs = 0, outsideMs = 0, lookedMs = 0;
    bool hot = false, wasOutside = false, sentDark = false, again = false;
    // Dark until outside power and the charger state are both known (at most
    // kSourceWaitMs), so the first light is already the right one, and fades
    // in. On this board revision the LEDs have no 5 V rail on battery, so
    // they stay off and the data pin stays silently low on battery.
    const uint32_t startMs = nowMs();
    uint32_t waitStartMs = startMs, waitLimitMs = kSourceWaitMs;
    bool waiting = true, ext = false, onBattery = false, looked = false;
    Settings s;   // look.pilot points into it
    sig::Look look;
    sig::Status status;
    st->player.hold();
    for (;;) {
        const uint32_t now = nowMs();
        if (!looked || now - lookedMs >= kLookMs) {
            looked = true, lookedMs = now;
            s = snapshot();
            look.brightness = s.brightness;
            memcpy(look.idle, s.idle, sizeof look.idle);
            look.pilot = s.pilot;
            look.pilots = kPilots;
            look.flashMs = s.flashMs;
            look.beep = s.beep;
            bool online = eth::online();
            int speed, drops;
            uint32_t ip;
            bool direct;
            bool linked = eth::linkInfo(&speed, &ip, &direct, &drops);
            if (linked && !wasLinked) linkedMs = now;
            wasLinked = linked;
            status.radioFault = radioFault;
            status.baseLost = !online && baseLost(now);
            hw::Power p;
            power::snapshot(p);
            // PoE means a cable is in: Ethernet that did not start shows there too.
            status.offline = (linked && !online && now - linkedMs >= kNoAddressMs) ||
                             (p.source == hw::Source::Poe && eth::failed());
            ext = outside(p);
            onBattery = p.source == hw::Source::Battery;
            if (ext && !wasOutside) {
                outsideMs = now;
                waiting = true;
                waitStartMs = now;
                sentDark = false;   // clear any garbage latched as 5 V came up
                st->player.hold();
            } else if (!ext && wasOutside) {
                waiting = true;
                waitStartMs = now;
                st->player.hold();
                memset(st->pixels, 0, sizeof st->pixels);
            }
            wasOutside = ext;
            // Wait until we know whether a battery is fitted or charging (not just
            // that the charger answered), so a cold boot with a battery above
            // 3.9 V does not fade in blue before the charger starts. When charging
            // is enabled and battery presence is still unsure, wait up to
            // kChargeWaitMs so a slow charger start does not flash blue or white.
            const bool maybeCharging = p.settings.charge && p.charge == hw::Charge::None && !p.battery.known;
            waitLimitMs = maybeCharging ? kChargeWaitMs : kSourceWaitMs;
            const bool powerReady = p.charge == hw::Charge::Pre || p.charge == hw::Charge::Fast ||
                                    (p.charge != hw::Charge::Unknown && p.battery.known);
            portENTER_CRITICAL(&lock);
            status.pairing = pairing;
            memcpy(status.row, pairingRow, sizeof status.row);
            portEXIT_CRITICAL(&lock);
            const bool row = status.pairing == sig::Pairing::Row;   // does not wait for the charger
            if (ext && waiting && (powerReady || row || now - waitStartMs >= waitLimitMs)) {
                if (!sentDark && sendDark()) sentDark = true, sentMs = now;
                waiting = false;
                st->player.fadeIn(now);
            }
            float elevation;
            bool sunKnown = sun(now, &elevation);
            look.maxLevel = (uint8_t)daylight::maxLevel(p.source == hw::Source::Poe, sunKnown, elevation);
            look.rowLevel = (uint8_t)daylight::maxLevel(true, sunKnown, elevation);
            look.budgetMa = p.source == hw::Source::Poe ? sig::kBudgetMaPoe : sig::kBudgetMa;
            if (st->player.labOn(now) && p.tempC.known && p.tempC.value >= kLabHotC) {
                ESP_LOGW(kTag, "lab ended: the timer is at %.0f C", p.tempC.value);
                st->player.labOff();
                hot = true;
            }
            status.lowBattery = p.low;
            status.turningOff = p.turningOff;
            status.updating = updating;
            status.battery = !ext;
            status.charge = chargeShown(p, now - outsideMs < kChargeStartMs);
            status.batPct = p.batPct.known ? (int8_t)p.batPct.value : -1;
            status.lights = powered(p) ? lights : sig::Lights::Off;
            showing = status.lights != sig::Lights::Off;
            if (online && !wasOnline) st->player.ready(now);   // each time the network comes (back)
            wasOnline = online;
        }

        uint32_t waitMs = st->player.render(now, look, status, st->frame);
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
        if (onBattery) {
            // Once source is Battery, do not drive pulses into the unpowered
            // LED chain. (At boot, dark() sends one frame and Unknown sends
            // dark every kBootDarkMs until the first power reading lands.)
        } else if (!ext || waiting) {
            // Before the power source and charger state are known (within
            // kSourceWaitMs), re-send dark regularly to clear any late
            // power-on latch.
            const uint32_t bootLimitMs = ext ? waitLimitMs : kSourceWaitMs;
            const bool bootWindow = (ext ? now - waitStartMs : now - startMs) < bootLimitMs;
            if (!sentDark || (bootWindow && now - sentMs >= kBootDarkMs)) {
                if (sendDark()) sentDark = true, sentMs = now;
                memset(st->pixels, 0, sizeof st->pixels);
            }
            if (bootWindow && waitMs > kBootDarkMs) waitMs = kBootDarkMs;
        } else {
            const bool changed = memcmp(st->frame.grb, st->pixels, sizeof st->pixels);
            if ((changed || again || now - sentMs >= kRefreshMs) && send(st->frame.grb)) {
                again = changed || !again;   // the second time comes with the next frame
                memcpy(st->pixels, st->frame.grb, sizeof st->pixels);
                sentMs = now;
            }
            if (again && waitMs > sig::kFrameMs) waitMs = sig::kFrameMs;
        }
        if (st->frame.toneHz != st->toneHz) {
            st->toneHz = st->frame.toneHz;
            tone(st->toneHz);
        }
        uint8_t e;
        if (xQueueReceive(events, &e, pdMS_TO_TICKS(waitMs)) == pdTRUE) {
            if (e == kWake) looked = false;
            else handle(e, nowMs());
        }
    }
}

void post(uint8_t e) {
    if (events) xQueueSend(events, &e, 0);
}

void defaults(Settings& s) {
    // By channel, 1 to 8: red, orange, yellow, green, teal, blue, violet, pink.
    // The web page's LAMPS has the same list.
    static const uint8_t kChannelColours[kPilots][3] = {
        {255, 0, 0}, {255, 80, 0}, {255, 176, 0}, {0, 255, 0},
        {0, 255, 160}, {0, 80, 255}, {110, 0, 255}, {255, 0, 120}};
    s = Settings();
    s.brightness = 100;
    s.idle[0] = 0, s.idle[1] = 0, s.idle[2] = 255;
    memcpy(s.pilot, kChannelColours, sizeof s.pilot);
    s.flashMs = 400;
    s.beep = false;
}

struct Stored {
    uint8_t version;
    Settings settings;
};

}  // namespace

void dark() {
    if (lineUp()) sendDark();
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

    if (!lineUp()) return;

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

void raceStaged(uint32_t startMs) {
    portENTER_CRITICAL(&lock);
    stagedMs = startMs;
    portEXIT_CRITICAL(&lock);
    post(kStaged);
}

void raceCalledOff() { post(kCalledOff); }

void fadeOut() { post(kLeave); }

void selfTestBuzzer() { post(kTestTones); }

void selfTestLeds() { post(kTestWalk); }

void setRadioFault(bool fault) { radioFault = fault; }

void setLights(Lights l) {
    lights = l;
    post(kWake);
}

void setUpdating(bool on) {
    updating = on;
    post(kWake);
}

bool canShow() { return showing; }

void setPairing(sig::Pairing p, const sig::RowColour (&row)[sig::kRowColours]) {
    portENTER_CRITICAL(&lock);
    pairing = p;
    if (p == sig::Pairing::Row) memcpy(pairingRow, row, sizeof pairingRow);
    portEXIT_CRITICAL(&lock);
    post(kWake);
}

void updateTick() {
    static uint32_t lastMs = 0, phaseMs = 0;
    const uint32_t now = nowMs();
    const uint32_t dt = now - lastMs;
    if (lastMs && dt < 20) return;
    hw::Power p;
    power::snapshot(p);
    if (!powered(p)) return;
    if (!lineUp()) return;
    // A write to flash holds the ticks up: the light then waits, and goes on
    // from where it was.
    if (lastMs) phaseMs += dt < 60 ? dt : 60;
    const int full = p.source == hw::Source::Poe ? sig::kMaxLevelPoe : sig::kMaxLevel;
    const int level = full * sig::kStillPct / 100;
    sig::Frame f;
    sig::drawUpdating(f, phaseMs, phaseMs < sig::kFadeInMs ? (int)(level * phaseMs / sig::kFadeInMs) : level);
    if (send(f.grb)) lastMs = now;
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
