// The GPS now and then (power_plan.h): awake until the time pulse is locked to
// a fix, then in standby while the clock is held (gps_nmea.h, PpsClock), and
// awake again before it is let go. Tracking takes about 12 mA, standby 0.05
// (data sheet).
//
// No ESP-IDF here: test/test_power_plan.cpp.
#pragma once

#include <stdint.h>

#include "power_plan.h"

namespace gps {

class Nap {
public:
    static constexpr int64_t kSecondUs = 1000000;
    static constexpr int64_t kSettleUs = 10 * kSecondUs;         // locked so long: the clock's drift is known too
    static constexpr int64_t kTryUs = 5 * 60 * kSecondUs;        // no fix by then, indoors: another time
    static constexpr int64_t kNapUs = 15 * 60 * kSecondUs;

    // Whether it should be asleep now. locked: PpsClock::locked().
    bool step(int64_t nowUs, plan::Gps want, bool locked) {
        if (!locked) unlockedUs_ = nowUs;
        if (want != plan::Gps::NowAndThen) {
            asleep_ = want == plan::Gps::Off;
            sinceUs_ = nowUs;
            napping_ = false;
        } else if (!napping_) {
            asleep_ = false;
            if (nowUs - unlockedUs_ >= kSettleUs || nowUs - sinceUs_ >= kTryUs) asleep_ = napping_ = true, sinceUs_ = nowUs;
        } else if (nowUs - sinceUs_ >= kNapUs) {
            asleep_ = napping_ = false;
            sinceUs_ = nowUs;
        }
        return asleep_;
    }

private:
    bool asleep_ = false, napping_ = false;
    int64_t sinceUs_ = 0;      // asleep or awake, or the last time it was not now and then
    int64_t unlockedUs_ = 0;   // the last time without a lock
};

}  // namespace gps
