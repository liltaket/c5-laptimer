// GET /api/modes: how the timer spent its time (mode_record.h), of the timer
// itself or of a base station's copy. No ESP-IDF in here:
// test/test_mode_saver.cpp.
//
// {"log":{works: false if it cannot be read, all: nothing is missing; of a
//         copy also false while the timer has older ones than it,
//         newest: the place of the last record, 0: none}}
// with ?before=<at> (0: the newest) also "items", the newest first, and
// "more": whether there are older ones:
//   {at: where it is, boot, ms: on the clock of that boot, utc: the same in ms
//    since 1970 or null, from: whose time that is or null,
//    mode: "awake", "rest", "cable", "off" or "unknown",
//    why: what changed it, null if that is not known or it is a battery reading,
//    seat: of a "signal", from 0; a "drone" was heard on any channel,
//    for_ms: until the next item, null if not known,
//    mv, pct, temp_c, charging: the battery then, null if not known,
//    saving: of a battery reading, what was in use of "gps" and "cable"
//    (power_plan.h),
//    last: true and seen_ms: how long since then the timer is known to have
//    gone on so, null if not known: of the newest one}
//   {gap: true}   something is missing between the two beside it
#pragma once

#include <stddef.h>

#include "mode_record.h"

namespace modejson {

constexpr unsigned kItems = 40;       // of an answer
constexpr size_t kPartCap = 360;      // always fits what is added at once

class Log {
public:
    virtual ~Log() {}
    // The newest before this place (0: of all), the newest first; how many. -1: they could not be read.
    virtual int read(laps::Place before, laps::Placed* out, unsigned n) = 0;
    // Whether nothing is missing between these two.
    virtual bool joined(laps::Place, laps::Place) { return true; }
    // Every record there is. False: it could not be read.
    virtual bool all(void (*f)(void* me, laps::Place at, const laps::Record& r), void* me) = 0;
};

struct Head {
    const char* whose = "";   // before the rest, from a base station: "timer_id":"1A2B3C4D",
    bool all = false;
    laps::Place newest = 0;
    // The last moment the timer is known to have had nothing newer, on its
    // clock of that start.
    bool seen = false;
    uint16_t start = 0;
    uint32_t seenMs = 0;
};

class Out {
public:
    virtual ~Out() {}
    virtual void add(const char* text) = 0;
};

// log: null if there is none that can be read. before < 0: the head alone. False: no memory, or it could not be read, and
// what was added is no answer.
bool answer(Log* log, const Head& head, long before, Out& out);

}  // namespace modejson
