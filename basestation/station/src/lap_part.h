// Where the copies of the timers' laps and power modes, and what is kept for
// the pilots, lie on this board's flash.
#pragma once

#include "../../../firmware/src/lap_store.h"

namespace lapPart {
// Null: there is no such partition. After voiceStore::begin(), which gives the
// place up first.
laps::Flash* area();
laps::Flash* keptArea();   // the same goes for it
// For the power modes: the last 16 kB of the coredump partition's 64. A crash
// record that goes on into them is left alone (null, until a shorter one
// takes its place), and one that comes later writes over the copy: the timer
// has them too.
laps::Flash* modesArea();
}  // namespace lapPart
