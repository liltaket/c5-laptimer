// The laps saved on the timers (firmware/src/lap_store.h), copied here: they
// are there without a timer, and after a timer has begun anew. Another one of
// these holds the timers' power modes (firmware/src/mode_record.h).
//
// The timer gives them newest first, a page at a time (gate::SavedPage).
// Here they lie in the order they came, in a ring of their own. A From record
// says where a row begins, as each block's first record does:
//   From   start: the area's id, ms: the place of the record after it, each
//          next one at the place before; number: how many places above it hold
//          nothing on the timer. low 1: nothing is before ms, and no record
//          follows.
//
// What is held of an area is a few spans of places. The timer is asked for
// what is above the newest span, then for what is between them, then below.
//
// A Cleared record comes like any other: all up to its place is forgotten
// here too, at once, and overwritten a little at a time.
//
// No ESP-IDF or Arduino in here: test/test_lap_copy.cpp. One task at a time.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../../firmware/src/gate_link.h"
#include "../../firmware/src/lap_store.h"

namespace base {

class LapCopy {
public:
    bool begin(laps::Flash& flash, uint32_t random);
    bool works() const { return store_.ready(); }

    struct Next {
        bool ask = false;         // the timer has more that is wanted here
        laps::Place before = 0;   // before this place
        bool failed = false;      // not all of the page could be stored: ask from the newest again, after a while
    };
    // A page from the timer. The same question again: there is no room before
    // tick() has made some.
    Next add(const gate::SavedPage& page);
    // Often. At most one erase, which stops both cores for 50 to 500 ms, and only
    // when it may; or a few short writes.
    void tick(uint32_t nowMs, bool mayErase);

    // The only area there are laps of, or 0.
    uint16_t onlyArea() const { return areas_ == 1 ? area_[0].id : 0; }
    unsigned laps(uint16_t area) const;
    laps::Place newest(uint16_t area) const;
    // Everything the timer had below the newest place is here.
    bool whole(uint16_t area) const;
    laps::Place forgotten(uint16_t area) const;   // up to here
    bool forgetting() const { return wipeAt_; }   // and some of it is not overwritten yet
    uint32_t failures() const { return store_.failures(); }

    using Lap = laps::Placed;
    // The newest before this place (0: of all), the newest first; how many.
    unsigned read(uint16_t area, laps::Place before, Lap* out, unsigned n);
    // Every record of that area, a forgotten one too, some twice, in no order.
    // False: it could not be read.
    bool all(uint16_t area, void (*f)(void* me, laps::Place at, const laps::Record& r), void* me);
    // Whether the timer had nothing between these two that is not here.
    bool joined(uint16_t area, laps::Place a, laps::Place b) const {
        const Span* s = spanAt(area, a);
        return s && s == spanAt(area, b);
    }

private:
    static constexpr unsigned kAreas = 8;    // as many as timers held (pairs.h)
    // A block that goes takes with it what came in it: a few laps of each
    // sitting, and so as many holes, which are read again next.
    static constexpr unsigned kSpans = 96;
    static constexpr unsigned kWipes = 16;               // records a tick
    static constexpr uint32_t kFailedMs = 10000;
    struct Area {
        uint16_t id;
        laps::Place cleared;
    };
    struct Span {   // first to last: what the timer has there is here
        uint16_t area;
        laps::Place first, last;   // first 0: and nothing is before it
        uint16_t laps, records;
    };
    // Goes through a row: the place of each record on its timer.
    struct Row {
        uint16_t area = 0;
        laps::Place next = 0;   // of the record that follows, 0: no row
        uint32_t block = 0;
        laps::Place step(laps::Place at, const laps::Record& r);
    };

    Area* areaOf(uint16_t id, bool make);
    bool index();
    void cover(uint16_t area, laps::Place first, laps::Place last, unsigned laps, unsigned records);
    const Span* spanAt(uint16_t area, laps::Place at) const;
    bool put(const laps::Record& r);
    bool putFrom(uint16_t area, laps::Place first, uint32_t above, bool end);
    unsigned share() const;
    bool wipe();

    laps::Store store_;
    Area area_[kAreas] = {};
    unsigned areas_ = 0;
    Span span_[kSpans] = {};
    unsigned spans_ = 0;
    uint16_t rowArea_ = 0;       // the row that is being written, and its next place
    laps::Place rowNext_ = 0;
    laps::Place wipeAt_ = 0;     // the block (its first place) to look through next, 0: nothing to overwrite
    bool failed_ = false;
    uint32_t failedMs_ = 0;
};

}  // namespace base
