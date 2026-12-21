// What the base station's LapRF bridge (station/src/laprf_gate.cpp) passes
// on, without Arduino so the PC tests (test/test_base_link.cpp) run it:
// which passes are the client's, and when the timer hears of its race.
#pragma once

#include <stdint.h>

#include "base_link.h"

namespace bridge {

// The client's race is told to the timer on each change and, while it runs,
// on each timer start and again this often: the timer forgets it after
// gate::kLapRFRaceForgetMs without word, so a stop that got lost, or a base
// station gone, does not keep it awake for good.
constexpr uint32_t kTellRaceAgainMs = 30000;
static_assert(kTellRaceAgainMs * 2 < gate::kLapRFRaceForgetMs, "told again before the timer forgets, if one is lost");

// A pass made at localMs (this clock) is the client's if it was made after
// the client connected, however late it comes: the timer keeps passes while
// the link is down.
inline bool clientsPass(uint32_t localMs, uint32_t connectedAtMs) { return (int32_t)(localMs - connectedAtMs) >= 0; }

// The link's passes for the client, each once: those of the timer's current
// boot made since the client connected, however late the link brings them.
// A client that connects again gets none twice.
class PassFeed {
public:
    void connected(uint32_t nowMs) { connectedAtMs_ = nowMs; }
    // report(seat, ageMs, peak) for each new pass, its age on this clock;
    // stops at one it cannot place yet (no clock from this timer boot).
    template <class Report>
    void feed(const base::Link& link, uint32_t nowMs, Report report) {
        for (; next_ <= link.passCount(); ++next_) {
            const base::StoredPass* p = link.pass(next_);
            if (!p) continue;   // fell out of the link's ring
            if (p->boot != link.boot()) {   // from before the timer restarted
                ++skipped_;
                continue;
            }
            uint32_t localMs;
            if (!link.toLocalMs(p->pass.ms, &localMs)) return;   // no clock yet: try again
            if (!clientsPass(localMs, connectedAtMs_)) {
                ++skipped_;
                continue;
            }
            uint32_t age = nowMs - localMs;
            if ((int32_t)age < 0) age = 0;   // a few ms ahead from jitter
            report(p->pass.seat, age, p->pass.peak);
        }
    }
    uint32_t skipped() const { return skipped_; }

private:
    uint32_t next_ = 1;   // the link's number of the next pass to look at
    uint32_t connectedAtMs_ = 0;
    uint32_t skipped_ = 0;
};

class RaceTeller {
public:
    // Whether to tell the timer the client's race now; told() once the
    // command is queued.
    bool due(uint8_t race, uint16_t boot, uint32_t nowMs) const {
        // A timer that has just started knows of no race: only a running one is news.
        return boot && (race != race_ || (race && (boot != boot_ || nowMs - toldMs_ >= kTellRaceAgainMs)));
    }
    void told(uint8_t race, uint16_t boot, uint32_t nowMs) {
        race_ = race;
        boot_ = boot;
        toldMs_ = nowMs;
    }

private:
    uint8_t race_ = 0;
    uint16_t boot_ = 0;
    uint32_t toldMs_ = 0;
};

}  // namespace bridge
