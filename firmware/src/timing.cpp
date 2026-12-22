#include "timing.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <new>

#include "c5lt.h"
#include "channel_finder.h"
#include "laprf_tcp.h"
#include "detect.h"
#include "dump.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "gate_link.h"
#include "laprf_usb.h"
#include "leds.h"
#include "lora.h"
#include "nvs.h"
#include "race.h"
#include "rest.h"

namespace timing {
namespace {

// Seat 1 on 5800 MHz at this threshold (wire units), the others off, and
// LiveTime's conventions, until LiveTime or the web GUI says otherwise.
constexpr uint16_t kStartupMhz = 5800;
constexpr uint16_t kStartupThreshold = 2300;
constexpr bool kLiveTimeMode = true;

// A race over the cable and one through a base station are forgotten alike.
static_assert(laprf::kRaceForgetMs == gate::kLapRFRaceForgetMs);

scan::Core* scanner = nullptr;

struct LaprfPort : laprf::Port {
    // Never waits: a disconnected or slow scoring computer must not stall
    // the scan (laprf_outbox.h).
    bool write(const uint8_t* data, size_t size) override { return laprftcp::write(data, size); }
    void frequencies(const uint16_t* mhz) override { scanner->setFrequencies(mhz); }
    void gains(const uint16_t* gain) override {
        for (unsigned i = 0; i < laprf::kSeats; ++i)
            scanner->setSlotGain((int)i, laprf::receiveGain(gain[i], scan::kDefaultGain, scanner->gainMax()));
    }
    bool loadConfiguration(uint8_t* data, size_t size) override {
        if (size != laprf::kStoredConfigurationSize) return false;
        nvs_handle_t handle;
        if (nvs_open("laprf", NVS_READONLY, &handle) != ESP_OK) return false;
        size_t storedSize = 0;
        bool ok = nvs_get_blob(handle, "cfg1", nullptr, &storedSize) == ESP_OK &&
                  storedSize == size;
        if (ok) {
            size_t readSize = size;
            ok = nvs_get_blob(handle, "cfg1", data, &readSize) == ESP_OK &&
                 readSize == size;
        }
        nvs_close(handle);
        return ok;
    }
    bool saveConfiguration(const uint8_t* data, size_t size) override {
        if (size != laprf::kStoredConfigurationSize) return false;
        nvs_handle_t handle;
        if (nvs_open("laprf", NVS_READWRITE, &handle) != ESP_OK) return false;

        size_t storedSize = 0;
        if (nvs_get_blob(handle, "cfg1", nullptr, &storedSize) == ESP_OK &&
            storedSize == size) {
            uint8_t stored[laprf::kStoredConfigurationSize];
            size_t readSize = sizeof stored;
            if (nvs_get_blob(handle, "cfg1", stored, &readSize) == ESP_OK &&
                readSize == size && memcmp(stored, data, size) == 0) {
                nvs_close(handle);
                return true;
            }
        }

        esp_err_t result = nvs_set_blob(handle, "cfg1", data, size);
        if (result == ESP_OK) result = nvs_commit(handle);
        nvs_close(handle);
        return result == ESP_OK;
    }
} laprfPort;
laprf::Core laprfCore(laprfPort);

// The pass finder's settings and calibration, in the LapRF core's NVS space.
struct DetectStore : detect::Store {
    bool load(uint8_t* data, size_t size) override {
        nvs_handle_t handle;
        if (nvs_open("laprf", NVS_READONLY, &handle) != ESP_OK) return false;
        size_t got = size;
        bool ok = nvs_get_blob(handle, "detect", data, &got) == ESP_OK && got == size;
        nvs_close(handle);
        return ok;
    }
    bool save(const uint8_t* data, size_t size) override {
        nvs_handle_t handle;
        if (nvs_open("laprf", NVS_READWRITE, &handle) != ESP_OK) return false;
        esp_err_t result = nvs_set_blob(handle, "detect", data, size);
        if (result == ESP_OK) result = nvs_commit(handle);
        nvs_close(handle);
        return result == ESP_OK;
    }
    // The pass end the page set before the finder existed (/api/passend).
    bool loadLegacyDrop(uint16_t* wire) override {
        nvs_handle_t handle;
        if (nvs_open("laprf", NVS_READONLY, &handle) != ESP_OK) return false;
        bool ok = nvs_get_u16(handle, "exitdrop", wire) == ESP_OK;
        nvs_close(handle);
        return ok;
    }
} detectStore;
// In LP RAM when it has room (begin()): the main SRAM under the dump bank
// has no room left for it.
detect::Detector* detector = nullptr;

// The scan's 32-bit microsecond time, extended to the 64-bit clock.
void onSample(unsigned slot, uint16_t rssi, uint32_t sampleUs) {
    const uint64_t now = (uint64_t)esp_timer_get_time();
    const uint32_t age = (uint32_t)now - sampleUs;
    laprfCore.sample((uint8_t)slot, rssi, now - age);
}

// The search for a drone's channel. The finder is the scan task's; the
// others ask for it and see its last view.
constexpr int kFindReadings = 4;   // between two scan cycles: a seat is read a few ms later
find::Finder* finder = nullptr;    // in LP RAM when it has room, as the detector
portMUX_TYPE findLock = portMUX_INITIALIZER_UNLOCKED;
enum class FindAsked : uint8_t { No, Start, Stop } findAsked = FindAsked::No;   // under findLock
find::View findView;                                                             // under findLock
uint8_t findCount = 0;   // searches since the start (find::View::n), under findLock

// Takes what was asked and shows how it goes. True while it searches.
bool followFind(uint64_t nowUs) {
    portENTER_CRITICAL(&findLock);
    const FindAsked asked = findAsked;
    findAsked = FindAsked::No;
    portEXIT_CRITICAL(&findLock);
    if (asked == FindAsked::Start) finder->start(nowUs);
    if (asked == FindAsked::Stop || (finder->active() && race::underWay())) finder->stop();
    const find::View v = finder->view(nowUs);
    portENTER_CRITICAL(&findLock);
    if (findAsked == FindAsked::No) findView = v, findView.n = findCount;
    portEXIT_CRITICAL(&findLock);
    return finder->active();
}

void readChannels() {
    for (int i = 0; i < kFindReadings; ++i) {
        const uint16_t mhz = finder->next();
        float db;
        if (scanner->measureAt(mhz, &db)) finder->push(mhz, db, (uint64_t)esp_timer_get_time());
    }
}

bool fed = false;        // LapRF bytes from a client since the last step

std::atomic<bool> radioFault{false};   // written by the scan task

// The receiver's fault to the LEDs, the log and LiveTime's status record.
void setRadioFault(bool fault) {
    radioFault = fault;
    leds::setRadioFault(fault);
    laprfCore.setRadioReady(!fault);
}

void followRadio() {
    const bool fault = scanner->state() == scan::State::ErrRf;
    if (fault == radioFault) return;
    setRadioFault(fault);
    if (fault) ESP_LOGE("timing", "the 5.8 GHz receiver stopped answering: no passes until it is back");
    else ESP_LOGW("timing", "the 5.8 GHz receiver works again");
}

void onRaceState(uint8_t state) { race::setLapRFRace(state); }

void onPass(uint8_t slot, uint64_t peakMonoUs, uint16_t peak) {
    rest::activity(esp_timer_get_time());   // not its own time: it can have been held back
    webui::pass(slot, peakMonoUs, peak);
    race::pass(slot, peakMonoUs);
    lora::pass(slot, peakMonoUs, peak);
}

// A round of laps waits for the seats whose passes are still held back.
void holdRace(uint64_t nowUs) {
    static uint8_t held = 0;
    uint8_t state;
    uint32_t startMs;
    race::snapshot(&state, &startMs);
    const uint64_t agoUs = (uint64_t)((uint32_t)(nowUs / 1000) - startMs) * 1000;
    const uint8_t seats = state == gate::kRaceRunning ? detector->holding(nowUs > agoUs ? nowUs - agoUs : 0, nowUs) : 0;
    if (seats != held) race::hold(held = seats);
}

void feed(uint8_t byte) {
    fed = true;
    laprfCore.feed(byte, (uint64_t)esp_timer_get_time());
}

}  // namespace

void begin(scan::RadioPort& radio, bool radioOk) {
    static scan::Core core(radio, scan::kDefaultGain, radioOk);
    scanner = &core;
    core.onSample = onSample;
    uint8_t mac[6] = {};
    esp_efuse_mac_get_default(mac);
    laprfCore.setDecoderId(laprf::decoderIdFromMac(mac));
    laprfCore.onPass = onPass;
    laprfCore.onRaceState = onRaceState;
    void* mem = heap_caps_calloc_prefer(1, sizeof(detect::Detector), 2, MALLOC_CAP_RTCRAM, MALLOC_CAP_8BIT);
    if (!mem) {
        // Without it no pass is ever found: never run like that.
        ESP_LOGE("timing", "no memory for pass detection");
        abort();
    }
    detector = new (mem) detect::Detector(&detectStore);
    detector->begin();
    mem = heap_caps_calloc_prefer(1, sizeof(find::Finder), 2, MALLOC_CAP_RTCRAM, MALLOC_CAP_8BIT);
    if (mem) finder = new (mem) find::Finder();
    else ESP_LOGE("timing", "no memory for the channel search");
    laprfCore.setFinder(detector);
    laprfCore.begin((uint64_t)esp_timer_get_time(), radioOk, kStartupMhz, kStartupThreshold, kLiveTimeMode);
    setRadioFault(!radioOk);
}

void step() {
    const bool finding = finder && followFind((uint64_t)esp_timer_get_time());
    if (finding) rest::activity(esp_timer_get_time());
    // Either race keeps the timer awake.
    if (rest::step(esp_timer_get_time(), raceRunning())) rest::look(*scanner, laprfCore);
    else scanner->cycle((uint32_t)esp_timer_get_time());
    if (finding) readChannels();
    followRadio();
    fed = false;
    laprfCore.setClient(laprftcp::clientConnected(), (uint64_t)esp_timer_get_time());
    laprftcp::drain(feed);
    const bool command = webui::drain(laprfCore, *detector, (uint64_t)esp_timer_get_time());
    if (fed || command) rest::activity(esp_timer_get_time());
    webui::publish(laprfCore, *detector, (uint64_t)esp_timer_get_time());
    holdRace((uint64_t)esp_timer_get_time());
    laprfCore.tick((uint64_t)esp_timer_get_time());
    detector->tick((uint64_t)esp_timer_get_time(), !race::underWay(), race::lapRFRace() != 0);
    static uint32_t saveFailures = 0;
    if (detector->saveFailures() != saveFailures) {
        saveFailures = detector->saveFailures();
        ESP_LOGE("timing", "pass detection settings not saved (%lu failures), trying again", (unsigned long)saveFailures);
    }
}

void findChannel(bool on) {
    find::View v;
    if (on) v.state = finder ? find::State::Searching : find::State::None;
    portENTER_CRITICAL(&findLock);
    if (finder) findAsked = on ? FindAsked::Start : FindAsked::Stop;
    if (on && !++findCount) findCount = 1;
    v.n = findCount;
    findView = v;
    portEXIT_CRITICAL(&findLock);
}

find::View channelFound() {
    portENTER_CRITICAL(&findLock);
    const find::View v = findView;
    portEXIT_CRITICAL(&findLock);
    return v;
}

bool raceRunning() { return race::active(); }

bool receiverStopped() { return radioFault; }

uint32_t sampleCount() { return scanner ? scanner->samples : 0; }
bool scanning() { return scanner && scanner->state() == scan::State::Scan; }
const char* scanStateName() { return scanner ? scan::stateName(scanner->state()) : "starting"; }

size_t describe(char* out, size_t cap) {
    if (!cap || !scanner) return 0;
    const dump::Stats& d = dump::stats();
    int n = snprintf(out, cap,
                     "scan %s, MHz %u %u %u %u %u %u %u %u: %lu cycles, %lu samples, %lu failed dumps "
                     "(%lu timeouts, %lu incomplete)\n",
                     scan::stateName(scanner->state()), scanner->frequency(0), scanner->frequency(1),
                     scanner->frequency(2), scanner->frequency(3), scanner->frequency(4), scanner->frequency(5),
                     scanner->frequency(6), scanner->frequency(7), (unsigned long)scanner->cycles,
                     (unsigned long)scanner->samples, (unsigned long)scanner->failedDumps,
                     (unsigned long)d.timeouts, (unsigned long)d.incomplete);
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace timing
