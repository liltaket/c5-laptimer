#include "rest.h"

#include <math.h>

#include "c5lt.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gps.h"
#include "leds.h"
#include "mode_log.h"
#include "power.h"
#include "radio.h"
#include "rest_logic.h"
#include "saving.h"

namespace rest {
namespace {

const char* kTag = "rest";
constexpr int64_t kSourceUs = 500000;   // how often the power source and the cable are read

Policy policy;
Sentinel sentinel;
volatile bool resting = false;   // written by the scan task
bool batteryOnly = false, cable = false, low = false;
hw::SavingSettings settings;
int64_t sourceReadUs = -kSourceUs;
int64_t sinceUs = 0;
uint32_t looks = 0;

leds::Lights restLights() { return low ? leds::Lights::EventsOnly : leds::Lights::Off; }

void readSource(int64_t nowUs) {
    if (nowUs - sourceReadUs < kSourceUs) return;
    sourceReadUs = nowUs;
    hw::Power p;
    power::snapshot(p);
    batteryOnly = power::batteryOnly();
    cable = eth::online();
    const hw::SavingSettings was = settings;
    settings = saving::get();
    if (resting && settings.gpsSleep != was.gpsSleep) gps::setAsleep(settings.gpsSleep);
    if (p.low != low) {
        low = p.low;
        if (resting) leds::setLights(restLights());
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

void leave(int64_t nowUs, const char* why, modes::Why by, uint8_t seat = 0) {
    modelog::woke(by, seat);   // before resting says so
    resting = false;
    radio::wake();
    gps::setAsleep(false);
    leds::setLights(leds::Lights::All);
    ESP_LOGW(kTag, "awake: %s, after %lld s at rest (%lu looks)", why, (long long)((nowUs - sinceUs) / 1000000),
             (unsigned long)looks);
}

}  // namespace

bool active() { return resting; }

bool step(int64_t nowUs, bool raceRunning) {
    readSource(nowUs);
    bool want = policy.step(nowUs, settings.rest && batteryOnly, cable, raceRunning,
                            (int64_t)settings.restMin * 60 * 1000000);
    if (want && !resting) enter(nowUs);
    else if (!want && resting) {
        if (raceRunning) leave(nowUs, "a race", modes::Why::Race);
        else if (!settings.rest) leave(nowUs, "rest turned off", modes::Why::Setting);
        else if (!batteryOnly) leave(nowUs, "outside power", modes::Why::None);   // a mode of its own
        else if (cable) leave(nowUs, "a network cable", modes::Why::Network);
        else leave(nowUs, "a longer rest time", modes::Why::Setting);
    }
    return resting;
}

void activity(int64_t nowUs) {
    policy.activity(nowUs);
    if (resting) leave(nowUs, "a command", modes::Why::Command);
}

void look(scan::Core& scan, const laprf::Core& core, who::Watch* watch) {
    const int64_t start = esp_timer_get_time();
    ++looks;
    radio::wake();
    scan.recheck((uint32_t)start);
    for (int i = 0; i < scan::kSlots; ++i) {
        uint16_t rssi;
        if (!scan.probe(i, &rssi)) continue;
        const int threshold = (int)(core.seatInfo((unsigned)i).enter / 4);
        const int noise = sentinel.noise(i);
        if (sentinel.look(i, rssi, threshold)) {
            ESP_LOGW(kTag, "seat %d: signal %u (noise %d, threshold %d)", i + 1, rssi, noise, threshold);
            const int64_t now = esp_timer_get_time();
            policy.activity(now);
            leave(now, "a signal", modes::Why::Signal, (uint8_t)i);   // the radio stays up for the scan
            return;
        }
    }
    for (unsigned n = watch && watch->on() ? who::Watch::glances(settings.looksPerS) : 0; n; --n) {
        const uint16_t mhz = watch->glanceAt();
        who::Watch::Glance g;
        do {
            float db;
            if (!scan.measureAt(mhz, &db)) db = NAN;
            g = watch->glance(db, (uint64_t)esp_timer_get_time());
        } while (g == who::Watch::Glance::Again);
        if (g != who::Watch::Glance::Here) continue;
        ESP_LOGW(kTag, "a drone on %u MHz", mhz);
        const int64_t now = esp_timer_get_time();
        policy.activity(now);
        leave(now, "a drone", modes::Why::Drone);
        return;
    }
    radio::sleep();
    const int64_t left = 1000000 / settings.looksPerS - (esp_timer_get_time() - start);
    if (left > 0) vTaskDelay(pdMS_TO_TICKS((left + 999) / 1000));
}

}  // namespace rest
