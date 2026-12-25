// Saved laps as JSON, for the page (/api/laps). No ESP-IDF in here:
// test/test_lap_saver.cpp.
//
// saved:  {works: false if nothing is saved in this run, laps: kept from every
//          start, all: none of this start is missing (at a base station: none
//          the timer has is missing in its copy), waiting: of this start, not saved yet, lost: of this start,
//          never saved, full: they wait until nobody flies, clearing: asked to
//          forget them and not all are gone yet, failures, area, newest: the
//          place of the last one, which a clear is to name}
// record: {at: where it is, boot, and one of
//          n, seat, ms, peak, mhz                     a pass; mhz: the seat's channel then, 0 if not known;
//                                                     doubt: 1 when it perhaps is no lap, else none
//          round, start, final, end_by, laps, mins,
//          holeshot, min_lap_ms                       a round began
//          round, end                                 and ended
//          lent: true or false, ms                    a loan began or ended; a start begins without one
//          cleared                                    all up to that place forgotten
//          utc, ms, from}                             UTC in ms at ms on the timer's clock. The last
//                                                     one of a boot counts, for all its laps
#pragma once

#include <stddef.h>

#include "lap_saver.h"

namespace lapjson {
constexpr size_t kPartCap = 200;   // always fits either
// The length written, 0 if it did not fit (never cut short).
size_t saved(const laps::Saved& s, char* out, size_t cap);
size_t record(laps::Place at, const laps::Record& r, char* out, size_t cap);
}  // namespace lapjson
