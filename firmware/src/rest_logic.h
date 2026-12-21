// Rest: on battery, with nothing happening, the scan only looks now and
// then (rest.cpp). The rules here, without ESP-IDF, so the PC tests
// (test/test_rest.cpp) run this exact code.
//
// The timer rests only on its battery with no network cable (no PoE, no
// laptop, no LiveTime), no race running, and nothing for the set time
// (hw::SavingSettings): no pass and no command. Any of those wakes it at
// once. While it rests, the scan looks at every seat a few times a second
// and wakes on a signal kWakeOverRssi above the seat's noise, or near its
// pass threshold: a video transmitter turned on wakes it long before the
// drone reaches the gate.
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
// Within this of the seat's pass threshold one look wakes it (wire units /
// 4 = RSSI: laprf_usb.h kDefaultExitDrop).
constexpr int kNearThresholdRssi = 40;

// Deeper than rest: after kDeepUs at rest with no base station heard, the
// timer sleeps deep (rest.cpp: the scan, GPS and Ethernet off, the ESP in
// light sleep, woken by a LoRa packet, outside power or a timer to check the
// battery). After kOffUs of deep sleep it turns off (the charger's ship
// mode), and only PoE or USB power turns it on again.
constexpr int64_t kDeepUs = 60LL * 60 * 1000000;
constexpr int64_t kOffUs = 6LL * 60 * 60 * 1000000;

enum class Depth : uint8_t { Awake, Rest, Deep, Off };
const char* depthName(Depth d);

class Deeper {
public:
    // resting: Policy::step's answer. heard: a base station's poll since the
    // last step.
    Depth step(int64_t nowUs, bool resting, bool heard) {
        if (heard || depth_ == Depth::Awake) quietSinceUs_ = nowUs;   // the hour starts with the rest
        Depth d = !resting ? Depth::Awake : nowUs - quietSinceUs_ >= kDeepUs ? Depth::Deep : Depth::Rest;
        if (d == Depth::Deep && depth_ != Depth::Deep && depth_ != Depth::Off) deepSinceUs_ = nowUs;
        if (d == Depth::Deep && nowUs - deepSinceUs_ >= kOffUs) d = Depth::Off;
        // Turning off takes 10-15 s; only waking (outside power) undoes it.
        if (depth_ == Depth::Off && resting) d = Depth::Off;
        depth_ = d;
        return d;
    }
    Depth depth() const { return depth_; }

private:
    Depth depth_ = Depth::Awake;
    int64_t quietSinceUs_ = 0, deepSinceUs_ = 0;
};

inline const char* depthName(Depth d) {
    switch (d) {
        case Depth::Rest: return "rest";
        case Depth::Deep: return "deep sleep";
        case Depth::Off: return "off";
        case Depth::Awake:
        default: return "awake";
    }
}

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
