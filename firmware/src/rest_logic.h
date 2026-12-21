// Rest: on battery, with nothing happening, the scan only looks now and
// then (rest.cpp). The rules here, without ESP-IDF, so the PC tests
// (test/test_rest.cpp) run this exact code.
//
// The timer rests only on its battery with no network cable (no PoE, no
// laptop, no LiveTime), no race running, and nothing for kIdleUs: no pass
// and no command. Any of those wakes it at once. While it rests, the scan
// looks at every seat once per kLookUs and wakes on a signal kWakeOverRssi
// above the seat's noise, or near its pass threshold: a video transmitter
// turned on wakes it long before the drone reaches the gate.
#pragma once

#include <stdint.h>

namespace rest {

constexpr int64_t kIdleUs = 15LL * 60 * 1000000;
constexpr int64_t kLookUs = 250000;
constexpr int kSeats = 8;
// In the scan's 0-1023 RSSI (16 per dB). A dump's noise reading spreads over
// about 4 dB, so 6 dB above the seat's noise, twice in a row, is a signal.
constexpr int kWakeOverRssi = 96;
constexpr int kWakeLooks = 2;
// The noise reference follows a falling level quickly and a rising one by
// this much per look (0.25 dB/s): an approaching drone outruns it.
constexpr int kNoiseCreep = 1;
// Within this of the seat's pass threshold one look wakes it (wire units /
// 4 = RSSI: laprf_usb.h kDefaultExitDrop).
constexpr int kNearThresholdRssi = 40;

// When to rest. step() every scan step; activity() for a pass or a command.
class Policy {
public:
    // batteryOnly: running from the battery with no outside power. cable:
    // the network is up. raceRunning: the race state is not stopped.
    bool step(int64_t nowUs, bool batteryOnly, bool cable, bool raceRunning) {
        if (!batteryOnly || cable || raceRunning) lastUs_ = nowUs;
        resting_ = nowUs - lastUs_ >= kIdleUs;
        return resting_;
    }
    void activity(int64_t nowUs) {
        lastUs_ = nowUs;
        resting_ = false;
    }
    bool resting() const { return resting_; }

private:
    int64_t lastUs_ = 0;
    bool resting_ = false;
};

// Whether a look at the seats has seen a signal. reset() on each rest.
class Sentinel {
public:
    void reset() {
        for (int i = 0; i < kSeats; ++i) {
            have_[i] = false;
            over_[i] = 0;
        }
    }
    // One reading of a seat; thresholdRssi is its pass threshold. True: wake.
    bool look(int seat, int rssi, int thresholdRssi) {
        if (seat < 0 || seat >= kSeats) return false;
        if (rssi >= thresholdRssi - kNearThresholdRssi) return true;
        if (!have_[seat]) {
            have_[seat] = true;
            noise_[seat] = rssi;
            return false;
        }
        if (rssi >= noise_[seat] + kWakeOverRssi) return ++over_[seat] >= kWakeLooks;
        over_[seat] = 0;
        if (rssi < noise_[seat]) noise_[seat] -= (noise_[seat] - rssi + 3) / 4;
        else noise_[seat] += kNoiseCreep;
        return false;
    }
    int noise(int seat) const { return seat >= 0 && seat < kSeats && have_[seat] ? noise_[seat] : -1; }

private:
    bool have_[kSeats] = {};
    int noise_[kSeats] = {};
    int over_[kSeats] = {};
};

}  // namespace rest
