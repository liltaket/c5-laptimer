// What the base station's LapRF bridge (station/src/laprf_gate.cpp) passes
// on, without Arduino so the PC tests (test/test_base_link.cpp) run it:
// which passes are the client's, when the timer hears of its race, and the
// seats, which both sides change.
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
// The last pass looked at and whether a client was connected, kept over a
// restart of the base station.
struct Mark {
    uint16_t boot = 0, id = 0;
    bool client = false;
};
constexpr uint32_t kResumeMs = 60000;   // a client that comes back this soon after the start is the one from before

class PassFeed {
public:
    void connected(uint32_t nowMs) {
        connectedAtMs_ = nowMs;
        resuming_ = holding_;   // the first since the start goes on where it was; a later one starts anew
        holding_ = false;
        mark_.client = true;
    }
    void disconnected() { mark_.client = false; }
    // After a restart with a client connected: its passes made since are held
    // for it until it is back.
    void resume(const Mark& m, uint32_t nowMs) {
        if (!m.client || !m.boot) return;
        before_ = m;
        startMs_ = nowMs;
        holding_ = true;
    }
    const Mark& mark() const { return mark_; }
    // report(seat, ageMs, peak) for each new pass, its age on this clock;
    // stops at one it cannot place yet (no clock from this timer boot).
    template <class Report>
    void feed(const base::Link& link, uint32_t nowMs, Report report) {
        if (holding_ && nowMs - startMs_ < kResumeMs) return;
        holding_ = false;
        for (; next_ <= link.passCount(); ++next_) {
            const base::StoredPass* p = link.pass(next_);
            if (!p) continue;   // fell out of the link's ring
            if (p->boot != link.boot()) {   // from before the timer restarted
                ++skipped_;
                continue;
            }
            uint32_t localMs;
            if (!link.toLocalMs(p->pass.ms, &localMs)) return;   // no clock yet: try again
            mark_.boot = p->boot;
            mark_.id = p->pass.id;
            bool missed = resuming_ && p->boot == before_.boot && (int16_t)(p->pass.id - before_.id) > 0;
            if (!missed && (!mark_.client || !clientsPass(localMs, connectedAtMs_))) {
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
    Mark mark_, before_;
    bool holding_ = false, resuming_ = false;
    uint32_t startMs_ = 0;
};

// A seat as both sides can say it; frequency and trigger level only count
// while it is on. Gain only goes to the timer (-1 leaves it): it does not
// report it back.
struct Seat {
    bool on = false;
    uint16_t mhz = 0, t = 0;
    int gain = -1;
    bool operator!=(const Seat& o) const { return on != o.on || (on && (mhz != o.mhz || t != o.t)); }
};

// Keeps the client's seats and the timer's the same: the side that changed
// one since they last agreed wins. A change for the timer is asked again
// until the timer has confirmed it, as the link gives a command up after
// base::kCmdExpireMs; confirmed but not made, it is undone at the client.
class SeatSync {
public:
    static constexpr uint32_t kAgainMs = 6000;   // a change not confirmed: asked again
    static_assert(kAgainMs > base::kCmdExpireMs, "the one before is gone when it is asked again");
    static constexpr unsigned kLeaveFree = 3;     // places in the link's queue left for others

    // mine(seat) is the client's Seat; show(seat, slot) gives it the timer's.
    template <class Mine, class Show>
    void run(base::Link& link, uint32_t nowMs, Mine mine, Show show) {
        if (link.boot() != boot_) {   // a timer start: its seats are read again
            boot_ = link.boot();
            for (bool& k : known_) k = false;
        }
        const gate::Slot* slots = link.slots();
        if (!slots) return;
        for (unsigned i = 0; i < gate::kSeats; ++i) {
            Seat timer{slots[i].on, slots[i].mhz, slots[i].threshold, -1}, wanted = mine(i);
            auto take = [&] {
                show(i, slots[i]);
                agreed_[i] = timer;
                known_[i] = true;
                asking_[i] = false;
            };
            if (!known_[i] && asking_[i]) {   // not carried out before the timer restarted
                known_[i] = true;
                asking_[i] = false;
                agreed_[i] = timer;
            } else if (!known_[i]) {
                take();
                continue;
            }
            if (asking_[i]) {
                if (!(timer != asked_[i])) {
                    asking_[i] = false;
                    agreed_[i] = timer;
                } else if (link.seatSets(i) != sets_[i]) {   // the timer took it
                    if (!link.seatRead(i)) continue;
                    ++undone_;   // and has something else
                    take();
                    continue;
                } else if (nowMs - askedMs_[i] <= kAgainMs) {
                    continue;
                } else {
                    asking_[i] = false;   // never got there
                }
            }
            if (timer != agreed_[i]) {   // changed on the timer or its page
                ++fromTimer_;
                take();
                continue;
            }
            if (!(wanted != agreed_[i])) continue;
            gate::Poll p;
            p.cmd = gate::kCmdSetSlot;
            p.argLen = 7;
            const uint8_t a[7] = {(uint8_t)i, wanted.on, (uint8_t)wanted.mhz, (uint8_t)(wanted.mhz >> 8), (uint8_t)wanted.t,
                                  (uint8_t)(wanted.t >> 8), (uint8_t)(wanted.gain < 0 ? 255 : wanted.gain)};
            for (unsigned k = 0; k < sizeof a; ++k) p.args[k] = a[k];
            gate::SetSlot ok;
            if (!gate::setSlotArgs(p, ok)) {   // nothing the timer can do
                ++undone_;
                take();
                continue;
            }
            if (link.pendingCommands() + kLeaveFree >= base::kCmds || !link.command(p.cmd, a, sizeof a, nowMs)) continue;
            ++toTimer_;
            asked_[i] = wanted;
            asking_[i] = true;
            askedMs_[i] = nowMs;
            sets_[i] = link.seatSets(i);
        }
    }
    uint32_t toTimer() const { return toTimer_; }
    uint32_t fromTimer() const { return fromTimer_; }
    uint32_t undone() const { return undone_; }

private:
    uint16_t boot_ = 0;
    bool known_[gate::kSeats] = {}, asking_[gate::kSeats] = {};
    Seat agreed_[gate::kSeats], asked_[gate::kSeats];
    uint32_t askedMs_[gate::kSeats] = {}, sets_[gate::kSeats] = {};
    uint32_t toTimer_ = 0, fromTimer_ = 0, undone_ = 0;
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
