// Rest: on battery, with nothing happening, the scan only looks now and
// then (rest.cpp). The rules here, without ESP-IDF, so the PC tests
// (test/test_rest.cpp) run this exact code.
//
// The timer rests only on its battery with no network cable (no PoE, no
// laptop, no LiveTime), no race running, and nothing for the set time
// (hw::SavingSettings): no pass and no command. Any of those wakes it at
// once. While it rests, the scan looks at every seat a few times a second
// and wakes on a signal kWakeOverRssi above the seat's noise, near its pass
// threshold at one look: a video transmitter turned on wakes it long before
// the drone reaches the gate. While it listens for who flies, one on a channel
// that no seat has wakes it too (who_flies.h).
#pragma once

#include <stdint.h>

namespace rest {

constexpr int kSeats = 8;
// In the scan's 0-1023 RSSI (16 per dB). A dump's noise reading spreads over
// about 4 dB, so 6 dB above the seat's noise, twice in a row, is a signal.
constexpr int kWakeOverRssi = 96;
constexpr int kWakeLooks = 2;
// The noise reference follows a falling level quickly and a rising one by
// this much per look (at 4 looks a second 0.25 dB/s, at 8 0.5 dB/s): an
// approaching drone outruns it.
constexpr int kNoiseCreep = 1;
// Within this of where a seat's pass starts one look wakes it (wire units /
// 4 = RSSI: detect.h kDefaultDrop), if it is a signal: Auto can learn a level
// just over the noise.
constexpr int kNearThresholdRssi = 40;
// Noise reads no higher than this. For the near threshold, where the reference
// is not known yet or has crept up behind a drone that waits.
constexpr int kNoiseMost = 160;

// When to rest. step() every scan step; activity() for a pass or a command.
class Policy {
public:
    // allowed: rest is on and the timer runs from its battery with no
    // outside power. cable: the network is up. raceRunning: a race is
    // staged or running. idleUs: rest after this long with nothing.
    bool step(int64_t nowUs, bool allowed, bool cable, bool raceRunning, int64_t idleUs) {
        if (!allowed || cable || raceRunning) lastUs_ = nowUs;
        resting_ = nowUs - lastUs_ >= idleUs;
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
        const int noise = have_[seat] && noise_[seat] < kNoiseMost ? noise_[seat] : kNoiseMost;
        if (rssi >= thresholdRssi - kNearThresholdRssi && rssi >= noise + kWakeOverRssi) return true;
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
