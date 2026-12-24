// What goes into the lap store (lap_store.h) and when: each pass at once,
// one flash operation a tick, and blocks erased only while nobody flies. No
// ESP-IDF in here: test/test_lap_saver.cpp.
#pragma once

#include <stdint.h>

#include <atomic>

#include "lap_store.h"

namespace laps {

// Erased blocks kept ahead: 2040 records, over two hours of eight pilots
// with a pass every 30 s each.
constexpr unsigned kAhead = 8;
constexpr uint32_t kQuietMs = 2 * 60000;        // with no signal either
constexpr uint32_t kLongQuietMs = 10 * 60000;   // whatever is heard: beside Wi-Fi it is never silent
constexpr uint32_t kNoSignalMs = 2000;
constexpr uint32_t kEraseGapMs = 1000, kSlowGapMs = 10000;   // between two erases
constexpr uint32_t kSignalOver = 96;   // 6 dB over a seat's lowest floor, in the scan's 0-1023 RSSI

// Whether the scan may stand still for an erase. The scan's own task, but
// may() any.
class Quiet {
public:
    static constexpr unsigned kSeats = 8;
    enum class May : uint8_t { No, Slowly, Yes };

    // Every reading of a seat, and its noise floor as the detector has it (0:
    // not known). The floor follows a drone that waits with its video on, so
    // the lowest since the seat was tuned counts, and never more than
    // kMostNoise: a drone may be on already when its seat is tuned.
    void reading(unsigned seat, uint16_t rssi) { signal_ |= rssi >= lowest_[seat] + kSignalOver; }
    void floor(unsigned seat, uint16_t rssi) {
        if (rssi && rssi < lowest_[seat]) lowest_[seat] = rssi;
    }
    // Somebody is about to fly: the wait starts again too.
    void tuned(unsigned seat) { lowest_[seat] = kMostNoise, begun_ = false; }
    // busy: a race, a pass, or one held back, since the last step.
    void step(uint32_t nowMs, bool busy, bool resting) {
        if (busy || !begun_) busyMs_ = nowMs, begun_ = true;
        if (signal_) signalMs_ = nowMs, signal_ = false;
        const uint32_t quiet = nowMs - busyMs_;
        may_ = busy                                                         ? May::No
               : resting || (quiet >= kQuietMs && nowMs - signalMs_ >= kNoSignalMs) ? May::Yes
               : quiet >= kLongQuietMs                                       ? May::Slowly
                                                                             : May::No;
    }
    May may() const { return may_; }

private:
    // 12 dB; measured on seven seats at the default gain: 8.0 to 8.5, 99.9 %
    // under 10. With a gain that lifts the noise over this + kSignalOver only
    // the long wait allows an erase.
    static constexpr uint32_t kMostNoise = 192;
    uint32_t lowest_[kSeats] = {kMostNoise, kMostNoise, kMostNoise, kMostNoise, kMostNoise, kMostNoise, kMostNoise, kMostNoise};
    uint32_t signalMs_ = 0, busyMs_ = 0;
    bool begun_ = false, signal_ = false;
    std::atomic<May> may_{May::No};
};

class Clock {
public:
    virtual ~Clock() {}
    // The time of day, if it is known. The larger its source (more), the better.
    virtual bool date(Record* out) = 0;
};

// When a start's date is to be saved: once it is known, again when it is a
// better one or was corrected, and now and then among a start's many records.
// The last of a start counts.
class Dates {
public:
    bool due(uint32_t nowMs, Clock& from, Record* out);
    void saved(const Record& r) { have_ = true, last_ = r, since_ = 0; }
    void wrote() { ++since_; }   // any record
    void askAgain() { asked_ = false; }
    void forget() { have_ = asked_ = false; }

private:
    bool have_ = false, asked_ = false;
    Record last_;
    uint32_t askedMs_ = 0;
    unsigned since_ = 0;   // records after the last date
};

// Where the saver takes from. Any of them may be asked again.
class Source : public Clock {
public:
    // The number of the next pass, and one before it: false if it is no
    // longer held.
    virtual uint16_t nextPass() = 0;
    virtual bool pass(uint16_t number, Record* out) = 0;
    // The first round that started after the one at afterMs (none: the first
    // held), once it has begun; and when that at startMs ended, once it has.
    virtual bool roundAfter(const uint32_t* afterMs, Record* out) = 0;
    virtual bool roundEnd(uint32_t startMs, Record* out) = 0;
    // Whether somebody borrows the timer now.
    virtual bool lent() = 0;
};

struct Saved {
    bool works = false;       // false: nothing is saved in this run
    unsigned passes = 0;      // kept, from every start
    unsigned waiting = 0;     // of this start, not saved yet
    uint32_t lost = 0;        // of this start, gone before there was room
    bool full = false;        // no block is ready: they wait for a quiet moment
    bool clearing = false;    // asked to forget them, and not all are gone yet
    uint16_t area = 0;        // and the newest place: what askClear() goes by (lap_store.h)
    Place newest = 0;
    uint32_t failures = 0;
};

class Saver {
public:
    // Before the scan begins: finds what is there and erases what is missing
    // ahead. False: nothing is saved in this run. random: Store::begin()'s.
    bool begin(Flash& flash, uint32_t random);
    // A start's number: not one that has laps there. Another task's than
    // tick()'s may look for it: tick() does nothing until started().
    bool taken(uint16_t start) { return store_.ready() && store_.has(start); }
    void started(uint16_t start) { start_ = start; }

    // About ten times a second, below the scan. At most one write or erase,
    // so the scan runs in between.
    void tick(uint32_t nowMs, Source& from, Quiet::May may);
    // Any task: forget all laps up to this place. Those saved since whoever
    // asks looked stay.
    void askClear(Place upTo);
    Saved saved() const;   // of the last tick; the same task
    Store& store() { return store_; }

private:
    bool writeOne(uint32_t nowMs, Source& from);
    bool put(const Record& r);

    Store store_;
    std::atomic<uint16_t> start_{0};
    uint16_t next_ = 1;   // the first pass not saved
    unsigned waiting_ = 0;
    uint32_t lost_ = 0;
    bool full_ = false, failed_ = false;
    uint32_t failedMs_ = 0;
    bool haveRound_ = false, ended_ = true;   // the last round saved, and whether its end is
    uint32_t roundMs_ = 0;
    bool lent_ = false, lentSaved_ = false;   // now, and as the last record of it says
    uint32_t lentMs_ = 0;                      // since when
    Dates dates_;
    bool erased_ = false;
    uint32_t erasedMs_ = 0;
    bool wipeFailed_ = false;
    uint32_t wipeFailedMs_ = 0;
    std::atomic<Place> clearTo_{0};   // 0: nothing asked
};

}  // namespace laps
