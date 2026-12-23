// When the timer's power modes (mode_record.h) go to flash: each change at
// once, a battery reading now and then, and blocks erased only while nobody
// flies. No ESP-IDF in here: test/test_mode_saver.cpp. One task at a time.
#pragma once

#include <stdint.h>

#include "lap_saver.h"
#include "mode_record.h"

namespace modes {

constexpr uint32_t kBatteryEveryMs = 10 * 60000;
constexpr uint32_t kSettleMs = 10000;    // from the start, for the first reading of the charger
constexpr uint32_t kFlatMs = 20000;      // an off that did not happen shows by then
constexpr unsigned kAhead = 2;           // erased blocks: over two days of readings
// A loose plug must not wear the flash, nor push the days before out: more
// changes than this in an hour are not saved, and it is said to be unknown.
constexpr unsigned kChangesAnHour = 60;

// The last moment a start was seen alive: in memory that a restart leaves and
// a power loss does not. No default values, or each start would clear it.
struct Kept {
    uint32_t magic, ms;
    uint16_t start;
};

class Saver {
public:
    // Before the scan begins: it may erase. False: nothing is saved in this run.
    bool begin(laps::Flash& flash, uint32_t random, Kept* kept);
    bool taken(uint16_t start) { return store_.ready() && store_.has(start); }
    // A start's number, once, and how the one before ended (Restart, Crash,
    // PowerLost, or None).
    void started(uint16_t start, Why ended);

    // About ten times a second. At most one write or erase.
    void tick(uint32_t nowMs, const Now& now, laps::Clock& clock, laps::Quiet::May may);
    // The battery is about to be cut off: written at once, in one short write
    // or not at all.
    void flat(uint32_t nowMs, const Battery& battery);

    laps::Store& store() { return store_; }
    // Some of this start wait for room or were never saved.
    bool missing() const { return queued_ || lost_; }

private:
    static constexpr unsigned kQueue = 12;
    void change(uint32_t ms, const Now& now);
    bool push(const laps::Record& r);
    bool put(const laps::Record& r);
    bool writeOne(uint32_t nowMs, const Now& now, laps::Clock& clock);

    laps::Store store_;
    Kept* kept_ = nullptr;
    uint16_t start_ = 0;
    Mode mode_ = Mode::Unknown;   // as last recorded
    bool begun_ = false;          // the start has its first one
    bool flat_ = false;
    uint32_t flatMs_ = 0;
    uint32_t batteryMs_ = 0;      // the last reading recorded
    laps::Record queue_[kQueue];
    unsigned queued_ = 0;
    bool lost_ = false;           // changes since lostMs_ are not in the queue
    uint32_t lostMs_ = 0;
    uint32_t hourMs_ = 0;
    unsigned changes_ = 0;        // since then
    laps::Dates dates_;
    bool failed_ = false, erased_ = false;
    uint32_t failedMs_ = 0, erasedMs_ = 0;
};

}  // namespace modes
