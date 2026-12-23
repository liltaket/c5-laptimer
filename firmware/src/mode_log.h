// How this timer spends its time, on its flash: mode_saver.h with the parts of
// the timer that know (rest.h, power.h).
#pragma once

#include <stdint.h>

#include "gate_link.h"
#include "mode_json.h"
#include "mode_saver.h"

namespace modelog {

// After laplog::begin() and before the scan. Not in safe or update mode:
// nothing is saved then, and the next start says that it does not know.
void begin();
// Whether a start of this number is there: for laplog::newStart().
bool taken(uint16_t start);
// The peripheral task, every 100 ms, after power::poll() when that is due.
void poll();
// Any task: what woke the timer from rest. seat: of a signal.
void woke(modes::Why why, uint8_t seat = 0);
// The peripheral task: the battery is cut off next. Returns within some 20 ms,
// written or not.
void flat(int batteryMv);

// Any task. works false: nothing is saved in this run.
bool works();
// Any task: a page for the link. False: ask again.
bool page(laps::Place before, gate::SavedPage* out);
// Any task but the scan and the radio's: GET /api/modes (mode_json.h).
bool answer(long before, modejson::Out& out);

}  // namespace modelog
