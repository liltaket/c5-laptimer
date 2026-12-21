// When the W5500's PHY (its Ethernet transceiver) is powered. Looking for a
// link costs about 60 mA, which a timer on its battery at the gate, with no
// cable, spends for nothing. There it powers the PHY down and wakes it now
// and then to look for a cable; a powered-down PHY cannot see one plugged
// in. Anything other than a known battery source (PoE, USB, a source not
// known) keeps it powered, so PoE always finds it awake.
//
// No ESP-IDF here: test/test_eth_power.cpp.
#pragma once

#include <stdint.h>

namespace ethpower {

// On battery without a link this long (from boot, from the link going, or
// from leaving outside power) before the first power-down.
constexpr int64_t kNoLinkUs = 60LL * 1000000;
// Powered down this long, then powered up to look for a cable for kProbeUs:
// a cable plugged in on battery is found within about kAsleepUs + 3 s (the
// link takes about 2 s to come up, measured on the board).
constexpr int64_t kAsleepUs = 30LL * 1000000;
constexpr int64_t kProbeUs = 6LL * 1000000;
// The gap between looks while the timer sleeps deep (rest_logic.h): a cable
// still wakes it, for about 1 mA on average.
constexpr int64_t kDeepAsleepUs = 5LL * 60 * 1000000;

class Policy {
public:
    // onBattery: the power source is known to be the battery. asleepUs: the
    // gap between looks for a cable. Returns whether the PHY should be
    // powered now.
    bool step(int64_t nowUs, bool onBattery, bool link, int64_t asleepUs = kAsleepUs) {
        if (!onBattery || link) {
            needUs_ = nowUs;
            probing_ = false;
            if (!on_) set(true, nowUs);
        } else if (on_) {
            int64_t from = needUs_ > sinceUs_ ? needUs_ : sinceUs_;
            if (nowUs - from >= (probing_ ? kProbeUs : kNoLinkUs)) set(false, nowUs);
        } else if (nowUs - sinceUs_ >= asleepUs) {
            probing_ = true;
            ++probes_;
            set(true, nowUs);
        }
        return on_;
    }
    bool probing() const { return on_ && probing_; }
    uint32_t probes() const { return probes_; }

private:
    void set(bool on, int64_t nowUs) {
        on_ = on;
        sinceUs_ = nowUs;
    }
    bool on_ = true;
    bool probing_ = false;
    int64_t sinceUs_ = 0;   // on_ since
    int64_t needUs_ = 0;    // the last time outside power or a link needed it
    uint32_t probes_ = 0;
};

// When to try Ethernet and the web server again after they failed to start:
// after kFirstGapUs, then twice as long each time, up to kLastGapUs.
class Retry {
public:
    static constexpr int64_t kFirstGapUs = 10LL * 1000000;
    static constexpr int64_t kLastGapUs = 10LL * 60 * 1000000;
    // A try failed.
    void failed(int64_t nowUs) {
        nextUs_ = nowUs + gapUs_;
        gapUs_ = gapUs_ * 2 < kLastGapUs ? gapUs_ * 2 : kLastGapUs;
    }
    bool due(int64_t nowUs) const { return nowUs >= nextUs_; }

private:
    int64_t nextUs_ = 0, gapUs_ = kFirstGapUs;
};

}  // namespace ethpower
