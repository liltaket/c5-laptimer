// A base station follows several of its timers at once, for split times and
// speeds between them: up to kAtOnce that are on, the one in use (pairs.h)
// among them. Each has a link of its own (base_link.h), and all of them share
// the ring of turns (turns.h) of the one in use. The timers answer only their
// own base station, and need to know nothing of it.
//
// The one in use is asked as if it were alone, with its commands, laps, update
// and loans. Another one of them in use: the two links change timers, and both
// go on where they are. The others are timers held here whose pair is on the same channel:
// there is one radio. They are not asked while it is on another one, or has
// something else to do (follow: free). If more are held than there is room
// for, one that does not answer gives its place to the next: at once if it has
// not been heard there, else after kKeepPolls more than the quick ones.
//
// All are asked at the pace of the busiest: a drone past one of them is soon
// at the next.
//
// A link here takes about 9 kB, and is made when there is a timer for it: with
// one timer there is none. Nor is one made that would leave less than kLeaveBytes.
//
// Two or more that all have a good signal go to a faster speed together
// (air::kNear), where a round of polls takes a third of the time for 6 dB less
// reach. Never at two speeds at once: they could not hear each other.
//   up    the worse way's SNR is kUpDb or more for each of them for kSteadyMs,
//         and a race or passes are on. One with a weaker signal keeps them
//         back for kWeakMs more when it is lost: it is most often there again
//         soon, and could not hear them. Each is told the moment on its own
//         clock (gate::kCmdNear), and polls go on as before until then.
//   down  one of them comes under kDownDb, or loses kLostPolls in a row, or
//         one has not confirmed; or it is quiet, another set is heard, or
//         something else needs the radio. Those that answer are told; a timer
//         that hears no poll for the time it was given goes back by itself,
//         as does one that starts.
//   look  every so often back for a moment, to hear other sets, and to ask one
//         of its timers that is off: the one that is due and was asked longest
//         ago. Its time counts from when the radio is ready (tuned). When an
//         answer is lost it may be to a set that starts, as its hellos and
//         these packets spoil each other: then a longer look when its next
//         one is due.
// A timer from before this, or a single one: always the usual speed.
//
// GET /api/timers: {"ok":true,"max":4,"near":false,"snr_floor":-15.0,"timers":[{"id":"1A2B3C4D","name":"Gate 2","use":false,
//     "mine":true,"owner":"","guest":null or {"by":"Alex","round":true,"age_s":3} (as in /api/pair),
//     "start":true,"start_why":null or "guest", "round" or "link","start_wait_s":null,"board":null,
//     "why":null or "channel" (its pair is on another one, see pairs.h) or "room" (kAtOnce are followed)
//     or "memory" (too little is free here to follow one more),
//     "up":true,"boot":7,"run":123,"next":12,"sent_to":81234 or null,"race":0,"age":310,
//     "battery":true,"bat_pct":81,"charge":"none","source":"battery","low":false,"turning_off":false,"resting":false,
//     "to_timer":{"loss":0,"rssi":-60,"snr":9.5},"from_timer":{"loss":0,"rssi":-61,"snr":9.0}}],
//     and of friends' timers near: "others" and "back", see Pairs::around()}
//   near: at the faster speed; snr_floor: of the speed there is now; next: the number its next
//   pass gets here; sent_to: all its passes up to then, on its own clock, are here. age: ms since its last
//   answer. What follows is what it said last, as in /api/state, and stays when it is not up; null: not said.
//   up and all after it only of those followed.
// GET /api/state?timer=<id> and POST /api/cmd?timer=<id> are for that one, as
// without it for the one in use.
//
// No Arduino here: test/test_pairs.cpp.
#pragma once

#include <memory>

#include "pairs.h"

namespace base {

class Crew : private Pairs::Others {
public:
    static constexpr unsigned kAtOnce = 4;
    static constexpr uint32_t kTryMs = 20000;   // for a timer to answer before another one gets the place, when none does
    static constexpr unsigned kKeepPolls = 4;
    static constexpr uint32_t kOffMs = 2500;    // from one poll to those that are off to the next, at least; each every kBesideGapMs or later
    static constexpr float kUpDb = 0, kDownDb = -5;   // SF8 ends at -10
    static constexpr uint32_t kSteadyMs = 10000, kWeakMs = 3 * kBesideGapMs;
    static constexpr unsigned kLostPolls = 6;
    static constexpr uint32_t kAskMs = 1500;          // for each timer, to have confirmed
    static constexpr uint32_t kClearMs = 150;         // no poll begins so soon before the moment: it would still be on the air
    static constexpr uint32_t kSettleMs = 120;        // the timer looks at its clock every 100 ms
    static constexpr uint32_t kHoldMs = 1300, kHoldEachMs = 450;   // without a poll, and for each timer: four rounds and a long look
    static constexpr uint32_t kLeaveEachMs = 300;     // for each timer, to be told that it is over
    static constexpr uint32_t kLookPollMs = Turns::kGuestSlotMs + 30, kLookMs = 350;   // a poll begins within, also after a guest's turn; without one so long
    // Such a set's hellos begin 1170 to 1670 ms apart, and a loss is known 100 to 270 ms into one.
    static constexpr uint32_t kLongAfterMs = 850, kLongMs = 900, kLongEveryMs = 30000;
    static constexpr uint32_t kLookEveryMs = 30000;
    static constexpr uint32_t kWaitMs = 10000, kWaitMaxMs = 5 * 60000;    // after a try that did not hold, doubled each time
    static constexpr uint32_t kHeldMs = 60000;        // this one did
    static constexpr size_t kLeaveBytes = 40000;      // of memory, for the rest of the base station: no further timer is followed into it
    static constexpr uint32_t kMemoryMs = 1000;       // looked at again

    // freeBytes: the memory that is free now, null: enough.
    Crew(Link& use, Pairs& pairs, seal::Random random, size_t (*freeBytes)() = nullptr) : use_(use), pairs_(pairs), random_(random), freeBytes_(freeBytes) { pairs.followedBy(this); }
    ~Crew() { pairs_.followedBy(nullptr); }
    Crew(const Crew&) = delete;

    // Often, before the polls and Pairs::khz(). free: the radio is for the links now.
    void follow(bool free, uint32_t nowMs);
    // The radio runs at modulation() now: often, as long as it does.
    void tuned(uint32_t nowMs) {
        if (!ready_) ready_ = true, speedMs_ = nowMs;
    }
    // The next poll to one of the others, or 0. After the one in use has been asked for its own.
    size_t poll(uint32_t nowMs, uint8_t* out, size_t cap);
    // The modem's word on the last poll, whosever it was, the one in use included.
    void sendDone(bool ok, uint32_t nowMs) {
        each([&](Link& l) {
            if (l.sending()) l.sendDone(ok, nowMs);
        });
    }
    // True if it was for one of them.
    bool received(const uint8_t* data, size_t n, int rssi, float snr, uint32_t nowMs);
    // The radio is somewhere else: no answer is waited for.
    void radioLeaves(uint32_t nowMs);
    bool anyUp(uint32_t nowMs) const;
    // Why the radio may not be taken from one besides the one in use now: a
    // round there is staged, runs or is about to start. Or null.
    const char* raceHold(uint32_t nowMs) const override;

    // The link's modulation now.
    const air::Modulation& modulation() const { return speed_ == Speed::Near || speed_ == Speed::Leaving ? air::kNear : air::kModulation; }

    // At the faster speed, short looks away from it included.
    bool up() const { return nearMs_; }

    // Those besides the one in use.
    static constexpr unsigned kOthers = kAtOnce - 1;
    uint32_t id(unsigned i) const { return others_[i].link ? others_[i].id : 0; }
    const Link* link(unsigned i) const { return others_[i].link.get(); }
    // The one followed with that id, also the one in use; or null.
    Link* of(uint32_t id);

    // As Link::news(), of those besides the one in use, and which they are.
    uint32_t news(uint32_t nowMs) const;

    int api(char* out, size_t cap, size_t* len, uint32_t nowMs) const;

private:
    struct Other {
        std::unique_ptr<Link> link;   // none: the place is empty
        uint32_t id = 0;
        uint16_t net = 0;
        unsigned place = 0;           // in Pairs
        uint32_t sinceMs = 0;
    };
    Link& use_;
    Pairs& pairs_;
    seal::Random random_;
    size_t (*freeBytes_)();
    bool short_ = false;        // of memory, as looked at last
    uint32_t shortMs_ = 0;
    Other others_[kOthers];
    unsigned next_ = 0;   // the place in Pairs looked at next
    uint32_t offMs_ = kBesideGapMs;   // from one poll to those that are off to the next
    bool free_ = false;
    enum class Speed : uint8_t { Home, Asked, Near, Look, Leaving } speed_ = Speed::Home;
    uint32_t speedMs_ = 0;      // the moment asked for, or since when it is so
    bool ready_ = true;         // the radio, for a change of speed
    uint32_t steadyMs_ = 0;     // since when it could go up
    uint32_t lookMs_ = 0, lookFromMs_ = 0;   // how long the next look is, 0: none is due; and from when
    uint32_t longMs_ = 0;       // the last long one
    uint32_t nearMs_ = 0;       // since when it is up, looks included
    uint32_t waitMs_ = kWaitMs, waitFromMs_ = 0;
    bool waits_ = false;
    bool failed_ = false;       // why it leaves
    enum class Fit : uint8_t { Good, Weak, Not };
    Fit fit(uint32_t nowMs);
    // Every link here, the one in use the first.
    template <class F> void each(F f) {
        f(use_);
        for (Other& o : others_)
            if (o.link) f(*o.link);
    }
    void go(Speed s, uint32_t nowMs);
    void leave(bool failed, uint32_t nowMs);
    void goHome(bool failed, uint32_t nowMs);
    void pace(bool awaiting, uint32_t nowMs);
    bool wanted(unsigned place, Pairs::Timer* t) const;
    bool followed(unsigned place) const;
    bool sameNet(uint16_t net) const;
    void drop(Other& o);
    bool change(unsigned place) override;
    bool fits(uint32_t nowMs);
    void take(Other& o, unsigned place, const Pairs::Timer& t, bool wasOff, uint32_t nowMs);
    bool givesPlace(const Other& o, uint32_t nowMs) const;
    uint32_t lookEvery();
};

}  // namespace base
