#include "rest.h"

#include "board.h"
#include "c5lt.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gps.h"
#include "leds.h"
#include "lora.h"
#include "power.h"
#include "radio.h"
#include "rest_logic.h"
#include "saving.h"

namespace rest {
namespace {

const char* kTag = "rest";
constexpr int64_t kSourceUs = 500000;   // how often the power source and the cable are read
// Deep sleep: light sleep for up to kNapUs at a time, woken sooner by a LoRa
// packet (DIO1), then kAwakeMs for the tasks: the LoRa task answers a poll,
// the peripheral task reads the battery (so the cut-off still works) and
// sees outside power. No nap in the middle of a transfer on the LoRa SPI or
// the charger's I2C: a lock not had within kBusWaitMs skips that nap, and so
// does a powered Ethernet PHY (a look for a cable, or eth_off off).
constexpr uint64_t kNapUs = 10 * 1000000;
constexpr int kAwakeMs = 300;
constexpr int kBusWaitMs = 50;
// The turn-off after kOffUs takes 10-15 s. Still running this long after it:
// the charger did not take it, so it is asked again.
constexpr int64_t kOffRetryUs = 60 * 1000000;
// Light sleep isolates every pin by default (ESP_SLEEP_GPIO_RESET_WORKAROUND).
// These keep their levels instead: the outputs (the LoRa receiver stays on,
// chip selects high, the GPS line idle) and DIO1, the wake-up.
constexpr int kKeptPins[] = {board::kSpiSck,  board::kSpiMosi,  board::kEthCs,    board::kEthRst,
                             board::kLoraNss, board::kLoraDio1, board::kLoraNrst, board::kLoraTxen,
                             board::kLoraRxen, board::kLedData, board::kBuzzer,   board::kI2cSda,
                             board::kI2cScl,  board::kGpsTx};

Policy policy;
Sentinel sentinel;
volatile bool resting = false;   // written by the scan task
bool batteryOnly = false, cable = false, low = false;
hw::SavingSettings settings;
int64_t sourceReadUs = -kSourceUs;
int64_t sinceUs = 0;
uint32_t looks = 0;
Deeper deeper;
Depth depth = Depth::Awake;
uint32_t polls = 0;      // the LoRa task's count of polls from a base station
bool heard = false;      // a poll since the last step
int64_t deepSinceUs = 0;
int64_t offAskedUs = 0;
uint32_t naps = 0;

bool deep() { return depth == Depth::Deep || depth == Depth::Off; }

leds::Lights restLights() { return low ? leds::Lights::EventsOnly : leds::Lights::Off; }

void readSource(int64_t nowUs) {
    if (nowUs - sourceReadUs < kSourceUs) return;
    sourceReadUs = nowUs;
    hw::Power p;
    power::snapshot(p);
    batteryOnly = power::batteryOnly();
    cable = eth::online();
    hw::Lora l;
    lora::snapshot(l);
    if (l.gatePolls != polls) heard = true;
    polls = l.gatePolls;
    const hw::SavingSettings was = settings;
    settings = saving::get();
    if (resting && !deep() && settings.gpsSleep != was.gpsSleep) gps::setAsleep(settings.gpsSleep);
    if (p.low != low) {
        low = p.low;
        if (resting && !deep()) leds::setLights(restLights());
    }
}

void enter(int64_t nowUs) {
    resting = true;
    sinceUs = nowUs;
    looks = 0;
    sentinel.reset();
    leds::setLights(restLights());
    radio::sleep();
    if (settings.gpsSleep) gps::setAsleep(true);
    ESP_LOGW(kTag, "resting: on battery, no cable, nothing for %u min; the scan looks %u times a second%s",
             settings.restMin, settings.looksPerS, settings.gpsSleep ? ", GPS asleep" : "");
}

void leave(int64_t nowUs, const char* why) {
    resting = false;
    radio::wake();
    gps::setAsleep(false);
    leds::setLights(leds::Lights::All);
    ESP_LOGW(kTag, "awake: %s, after %lld s at rest (%lu looks)", why, (long long)((nowUs - sinceUs) / 1000000),
             (unsigned long)looks);
}

void enterDeep(int64_t nowUs) {
    deepSinceUs = nowUs;
    naps = 0;
    for (int pin : kKeptPins) gpio_sleep_sel_dis((gpio_num_t)pin);
    radio::stop();
    eth::setSlowLooks(true);
    gps::setAsleep(true);
    leds::setLights(leds::Lights::Off);
    ESP_LOGW(kTag, "deep sleep: no base station heard for %d min; off in %d h unless woken",
             (int)(kDeepUs / 60000000), (int)(kOffUs / 3600000000LL));
}

// After leave() when the timer wakes up fully, so the radio stays up.
void leaveDeep(int64_t nowUs, const char* why) {
    if (!radio::start()) ESP_LOGE(kTag, "Wi-Fi did not start again: the scan reads nothing");
    eth::setSlowLooks(false);
    if (resting) {   // back to rest, as enter() leaves it
        radio::sleep();
        gps::setAsleep(settings.gpsSleep);
        leds::setLights(restLights());
    }
    ESP_LOGW(kTag, "out of deep sleep: %s, after %lld min (%lu naps)", why,
             (long long)((nowUs - deepSinceUs) / 60000000), (unsigned long)naps);
}

// One nap of deep sleep, then the tasks' turn.
void nap() {
    if (eth::phyPowered() || !lora::holdForNap(kBusWaitMs)) return vTaskDelay(pdMS_TO_TICKS(kAwakeMs));
    if (!power::holdForNap(kBusWaitMs)) {
        lora::endNap();
        return vTaskDelay(pdMS_TO_TICKS(kAwakeMs));
    }
    ++naps;
    const gpio_num_t dio1 = (gpio_num_t)board::kLoraDio1;
    esp_sleep_enable_timer_wakeup(kNapUs);
    // The wake-up needs a level, and lora.cpp's handler must not see it: a
    // packet holds DIO1 high until the LoRa task reads it, so the interrupt
    // would fire without end and that task would never run.
    gpio_intr_disable(dio1);
    gpio_wakeup_enable(dio1, GPIO_INTR_HIGH_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    esp_task_wdt_reset();
    esp_light_sleep_start();
    esp_task_wdt_reset();
    gpio_wakeup_disable(dio1);
    gpio_set_intr_type(dio1, GPIO_INTR_POSEDGE);   // lora.cpp's
    gpio_intr_enable(dio1);   // an edge missed meanwhile: lora::endNap() serves the radio
    power::endNap();
    lora::endNap();
    vTaskDelay(pdMS_TO_TICKS(kAwakeMs));
}

}  // namespace

bool active() { return resting; }

bool step(int64_t nowUs, bool raceRunning) {
    readSource(nowUs);
    bool want = policy.step(nowUs, settings.rest && batteryOnly, cable, raceRunning,
                            (int64_t)settings.restMin * 60 * 1000000);
    const Depth was = depth;
    const bool wasDeep = deep();
    depth = deeper.step(nowUs, want, heard);
    heard = false;
    if (want && !resting) enter(nowUs);
    else if (!want && resting)
        leave(nowUs, raceRunning      ? "a race"
                     : !settings.rest ? "rest turned off"
                     : !batteryOnly   ? "outside power"
                     : cable          ? "a network cable"
                                      : "a longer rest time");
    if (wasDeep && !deep()) leaveDeep(nowUs, resting ? "a base station" : "woken");
    else if (!wasDeep && deep()) enterDeep(nowUs);
    if (depth == Depth::Off && (was != Depth::Off || nowUs - offAskedUs >= kOffRetryUs)) {
        if (was != Depth::Off)
            ESP_LOGW(kTag, "off: %d h of deep sleep; PoE or USB power turns it on again", (int)(kOffUs / 3600000000LL));
        else ESP_LOGE(kTag, "still running %d s after the turn-off: asking again", (int)(kOffRetryUs / 1000000));
        offAskedUs = nowUs;
        if (!power::turnOff()) ESP_LOGE(kTag, "could not turn off: not on battery");
    }
    return resting;
}

void activity(int64_t nowUs) {
    policy.activity(nowUs);
    if (resting) leave(nowUs, "a command");
    if (deep()) {   // the next step() agrees: the activity ends the rest
        leaveDeep(nowUs, "a command");
        depth = Depth::Awake;
    }
}

void look(scan::Core& scan, const laprf::Core& core) {
    if (depth == Depth::Deep || depth == Depth::Off) return nap();
    const int64_t start = esp_timer_get_time();
    ++looks;
    radio::wake();
    scan.recheck((uint32_t)start);
    for (int i = 0; i < scan::kSlots; ++i) {
        uint16_t rssi;
        if (!scan.probe(i, &rssi)) continue;
        const int threshold = (int)(core.seatInfo((unsigned)i).threshold / 4);
        const int noise = sentinel.noise(i);
        if (sentinel.look(i, rssi, threshold)) {
            ESP_LOGW(kTag, "seat %d: signal %u (noise %d, threshold %d)", i + 1, rssi, noise, threshold);
            const int64_t now = esp_timer_get_time();
            policy.activity(now);
            leave(now, "a signal");   // the radio stays up for the scan
            return;
        }
    }
    radio::sleep();
    const int64_t left = 1000000 / settings.looksPerS - (esp_timer_get_time() - start);
    if (left > 0) vTaskDelay(pdMS_TO_TICKS((left + 999) / 1000));
}

}  // namespace rest
