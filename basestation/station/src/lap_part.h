// Where the copy of the timers' laps lies on this board's flash.
#pragma once

#include "../../../firmware/src/lap_store.h"

namespace lapPart {
// Null: there is no such partition. After voiceStore::begin(), which gives the
// place up first.
laps::Flash* area();
}  // namespace lapPart
