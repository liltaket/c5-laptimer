// A base station follows several of its timers at once, for split times and
// speeds between them: up to kAtOnce that are on, the one in use (pairs.h)
// among them. Each has a link of its own (base_link.h), and all of them share
// the ring of turns (turns.h) of the one in use. The timers answer only their
// own base station, and need to know nothing of it.
//
// The one in use is asked as if it were alone, with its commands, laps, update
// and loans. The others are timers held here whose pair is on the same channel:
// there is one radio. They are not asked while it is on another one, or has
// something else to do (follow: free). If more are held than there is room
// for, one that does not answer gives its place to the next every kTryMs.
//
// All are asked at the pace of the busiest: a drone past one of them is soon
// at the next.
//
// A link here takes about 11 kB, and is made when there is a timer for it: with
// one timer there is none.
//
// GET /api/timers: {"ok":true,"max":4,"timers":[{"id":"1A2B3C4D","name":"Gate 2","use":false,
//     "why":null or "channel" (its pair is on another one: add it again) or "room",
//     "up":true,"boot":7,"run":123,"next":12,"sent_to":81234 or null,"race":0}]}
//   next: the number its next pass gets here; sent_to: all its passes up to
//   then, on its own clock, are here. boot to race only of those followed.
// GET /api/state?timer=<id> and POST /api/cmd?timer=<id> are for that one, as
// without it for the one in use.
//
// No Arduino here: test/test_pairs.cpp.
#pragma once

#include <memory>

#include "pairs.h"

namespace base {

class Crew {
public:
    static constexpr unsigned kAtOnce = 4;
    static constexpr uint32_t kTryMs = 20000;   // for a timer to answer before another one gets the place

    Crew(Link& use, Pairs& pairs, seal::Random random) : use_(use), pairs_(pairs), random_(random) {}

    // Often, before the polls and Pairs::khz(). free: the radio is for the links now.
    void follow(bool free, uint32_t nowMs);
    // The next poll to one of the others, or 0. After the one in use has been asked for its own.
    size_t poll(uint32_t nowMs, uint8_t* out, size_t cap);
    // The modem's word on that.
    void sendDone(bool ok, uint32_t nowMs) {
        if (polled_ && polled_->link) polled_->link->sendDone(ok, nowMs);
    }
    // True if it was for one of them.
    bool received(const uint8_t* data, size_t n, int rssi, float snr, uint32_t nowMs);
    // The radio is somewhere else: no answer is waited for.
    void radioLeaves();
    bool anyUp(uint32_t nowMs) const;

    // Those besides the one in use.
    static constexpr unsigned kOthers = kAtOnce - 1;
    uint32_t id(unsigned i) const { return others_[i].link ? others_[i].id : 0; }
    const Link* link(unsigned i) const { return others_[i].link.get(); }
    // The one followed with that id, also the one in use; or null.
    Link* of(uint32_t id);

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
    Other others_[kOthers];
    Other* polled_ = nullptr;
    unsigned next_ = 0;   // the place in Pairs looked at next
    bool free_ = false;
    bool noRoom_ = false;   // more are held than are followed
    bool wanted(unsigned place, Pairs::Timer* t) const;
    bool followed(unsigned place) const;
    bool sameNet(uint16_t net) const;
    void drop(Other& o);
    void take(Other& o, unsigned place, const Pairs::Timer& t, uint32_t nowMs);
};

}  // namespace base
