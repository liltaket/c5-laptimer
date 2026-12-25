// What the base station's LapRF bridge (station/src/laprf_gate.cpp) passes
// on, without Arduino so the PC tests (test/test_base_link.cpp) run it:
// which passes are the client's, when the timer hears of its race, and the
// seats, which both sides change.
#pragma once

#include <stdint.h>

#include <type_traits>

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

// The last pass looked at for a client, kept over a restart of the base
// station; client: one has been connected.
struct Mark {
    uint32_t timer;      // whose passes, 0: nobody's yet. Two timers can have the same boot
    uint16_t boot, id;   // of the pass; boot 0: none yet of this timer
    bool client;
};
static_assert(std::is_trivially_default_constructible_v<Mark>, "a constructor would run at each start, and clear what was kept over it");
constexpr uint32_t kMissedMs = 60000;      // a client that comes back gets the passes it missed made this long before, at most
constexpr unsigned kPassingsAhead = 4;     // passes given to the client's socket before it has taken the first: its queue holds 8
constexpr uint32_t kClockWaitMs = 2000;    // they wait this long for it to set the clock, which their times go by

// The link's passes for the client, each once: those made since it connected,
// however late the link brings them, and those it missed while it was gone or
// the base station or the timer restarted. The first client gets none from
// before it. No pass is looked at while no client is connected: they wait in
// the link's ring. One that a client should have had and never gets is counted.
class PassFeed {
public:
    void connected(uint32_t nowMs) {
        connectedAtMs_ = nowMs;
        back_ = mark_.client;
        mark_.client = connected_ = true;
        chosen_ = 0;
    }
    void disconnected() { connected_ = false; }
    // After a restart of the base station: where its client was.
    void resume(const Mark& m) { mark_ = m; }
    // What to keep over a restart: the pass before the first of those queued
    // that the socket has not taken yet.
    Mark mark(unsigned waiting) const { return waiting ? before_[(queued_ - waiting) % kQueue] : mark_; }
    // From take(): the pass went into the socket's queue.
    void queued() { before_[queued_++ % kQueue] = mark_; }
    // take(seat, ageMs, peak) for each new pass, its age on this clock; false
    // if it cannot be taken now: it comes again. Stops at one it cannot place
    // yet (no clock from this timer boot). clockSet: the client has set the
    // clock.
    template <class Take>
    void feed(const base::Link& link, uint32_t nowMs, bool clockSet, Take take) {
        if (!connected_) return;
        if (chosen_ != timerOf(link)) chosen_ = timerOf(link), chosenAtMs_ = nowMs;
        if (!link.boot()) return;   // one left again before it answered changes nothing
        if (mark_.timer != chosen_) {   // another timer: its passes are the client's since it was chosen
            if (mark_.timer) connectedAtMs_ = chosenAtMs_, back_ = false, mark_.boot = mark_.id = 0;
            mark_.timer = chosen_;
        }
        if (run_ != link.passRun()) {   // the link gets the timer's passes from the start again
            run_ = link.passRun();
            next_ = 1;
        }
        if (back_ && link.olderComing()) {   // those it missed may be among them
            if (!reaches(link)) return;
            for (unsigned k = link.olderRead(); k--;)
                if (!pass(link, link.older(k), nowMs, clockSet, take)) return;
        }
        for (; next_ <= link.passCount(); ++next_)
            if (!pass(link, link.pass(next_), nowMs, clockSet, take)) return;
    }
    uint32_t skipped() const { return skipped_; }   // from before the first client
    // Those a client should have had: dropped by the timer or the link's ring
    // before they came here, or made too long before it came back.
    uint32_t lost() const { return lost_; }

private:
    static constexpr unsigned kQueue = 8;   // laprftcp::Outbox::kPassings
    // The timer's id; one without goes by where it is on the air.
    static uint32_t timerOf(const base::Link& link) { return link.timerId() ? link.timerId() : link.net(); }
    bool had(const base::Link& link, const base::StoredPass& p) const {
        // The numbers go round: only so far back can the link still have one.
        if (p.boot == mark_.boot) return (uint16_t)(mark_.id - p.id) < base::kPasses;
        return mark_.boot == link.boot();   // from before the start of the timer that the mark is in
    }
    // While older ones are read: whether they go back to the first one missed,
    // or to one from before all of those.
    bool reaches(const base::Link& link) const {
        const base::StoredPass* p = nullptr;
        for (unsigned k = link.olderRead(); !p && k--;) p = link.older(k);
        if (!p) p = link.pass(1);
        if (!p) return link.passCount();   // number 1 fell out: so have those before it
        uint32_t localMs;
        return (mark_.boot == p->boot && (uint16_t)(mark_.id + 1 - p->id) <= base::kPasses) ||
               (link.toLocalMs(*p, &localMs) && (int32_t)(connectedAtMs_ - localMs) > (int32_t)kMissedMs);
    }
    // False: not now, it comes again.
    template <class Take>
    bool pass(const base::Link& link, const base::StoredPass* p, uint32_t nowMs, bool clockSet, Take& take) {
        if (!p) return true;   // fell out of the link's ring
        if (had(link, *p)) return true;
        uint32_t localMs;
        const bool clock = link.toLocalMs(*p, &localMs);
        if (!clock && p->boot == link.boot()) return false;   // not yet: try again
        // Those between it and the one before never came here. A timer start
        // counts its passes from 1.
        if (mark_.boot) lost_ += (uint16_t)(p->id - 1 - (p->boot == mark_.boot ? mark_.id : 0));
        mark_.boot = p->boot, mark_.id = (uint16_t)(p->id - 1);
        const bool missed = !clock || !clientsPass(localMs, connectedAtMs_);
        if (missed && !back_) {
            ++skipped_;
        } else if (!clock || (missed && connectedAtMs_ - localMs > kMissedMs)) {
            ++lost_;
        } else {
            if (missed && !clockSet && nowMs - connectedAtMs_ < kClockWaitMs) return false;
            uint32_t age = nowMs - localMs;
            if ((int32_t)age < 0) age = 0;   // a few ms ahead from jitter
            if (!take(p->seat, age, p->peak)) return false;
        }
        mark_.id = p->id;
        return true;
    }
    uint32_t next_ = 1;   // the link's number of the next pass to look at
    uint32_t run_ = 0;    // of these numbers (Link::passRun)
    uint32_t connectedAtMs_ = 0;
    uint32_t chosen_ = 0, chosenAtMs_ = 0;   // the link's timer, heard or not, and since when for this client
    uint32_t skipped_ = 0, lost_ = 0;
    Mark mark_{};
    Mark before_[kQueue] = {};   // the mark as each of the last ones was queued
    uint32_t queued_ = 0;
    bool connected_ = false;
    bool back_ = false;   // the client connected is not the first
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

// Keeps the client's seats and the timer's the same: a change at the client
// goes to the timer, also one made while no timer is heard or while it
// restarts, else the client takes the timer's. A change for the timer is asked
// again until the timer has confirmed it, as the link gives a command up after
// base::kCmdExpireMs; confirmed but not made, it is undone at the client.
class SeatSync {
public:
    static constexpr uint32_t kAgainMs = 6000;   // a change not confirmed: asked again
    static_assert(kAgainMs > base::kCmdExpireMs, "the one before is gone when it is asked again");
    static constexpr unsigned kLeaveFree = 3;     // places in the link's queue left for others

    // mine(seat) is the client's Seat; show(seat, slot) gives it the timer's.
    // The seats at the first call are nobody's wish: the timer's go first,
    // also over a client that asks for exactly those before a timer is heard.
    // Nor are they for another timer: that one's go first then.
    template <class Mine, class Show>
    void run(base::Link& link, uint32_t nowMs, Mine mine, Show show) {
        if (net_ != link.net()) {
            net_ = link.net();
            boot_ = 0;
            for (unsigned i = 0; i < gate::kSeats; ++i) agreed_[i] = mine(i);
        }
        if (link.boot() != boot_) {   // a timer start: its seats are read again, and nothing asked before holds
            boot_ = link.boot();
            for (bool& a : asking_) a = false;
        }
        const gate::Slot* slots = link.slots();
        if (!slots) return;
        for (unsigned i = 0; i < gate::kSeats; ++i) {
            Seat timer{slots[i].on, slots[i].mhz, slots[i].threshold, -1}, wanted = mine(i);
            auto take = [&] {
                show(i, slots[i]);
                agreed_[i] = timer;
                asking_[i] = false;
            };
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
            if (!(wanted != timer)) {
                agreed_[i] = wanted;
                continue;
            }
            if (!(wanted != agreed_[i])) {   // changed on the timer or its page
                ++fromTimer_;
                take();
                continue;
            }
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
    uint16_t boot_ = 0, net_ = 0;   // the timer's; net 0: not called yet
    bool asking_[gate::kSeats] = {};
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
