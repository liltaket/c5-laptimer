// The laps on flash in this timer: lap_saver.h with its flash (lap_flash.h),
// the passes the link keeps (lora.h), the rounds (race.h) and the time.
//
// What is saved is history. It is given out by before() alone, and never goes
// to the LapRF core, the race or the passes of /api/state: none of it can
// come out as a new lap.
#pragma once

#include <stdint.h>

#include "gate_link.h"
#include "lap_saver.h"

namespace laplog {

// Before bootId() is first asked for and before the scan: it may erase, the
// first time for half a second or more. Not in safe or update mode: nothing
// is saved then.
void begin();
// A number for this start that no lap saved has. For c5lt::bootId() alone.
uint16_t newStart();
// The peripheral task, every 100 ms.
void poll();
// The scan task's: whether somebody flies.
laps::Quiet& quiet();
// The peripheral task: what time it is, for a Kind::Date record.
laps::Clock& clock();

// Any task: as after the last poll(). works false: nothing is saved in this run.
laps::Place newest();
bool works();
// Any task: a page of them for the link. False: something is written or erased
// now, ask again.
bool page(laps::Place before, gate::SavedPage* out);
// Any task: what time it is (a Kind::Date record), from a page or the base
// station. For the date of the laps, while neither the GPS nor a time server
// tells this timer.
void told(const laps::Record& date);
// Any task but the scan and the radio's: they may wait for an erase.
laps::Saved saved();
// The newest saved before *at (0: of all), and where it is in *at. False if
// there is none.
bool before(laps::Place* at, laps::Record* out);
// Any task: forget those up to this place.
void clear(laps::Place upTo);

}  // namespace laplog
