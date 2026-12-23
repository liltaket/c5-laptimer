// Where the laps lie (lap_store.h): the one place that says which chip, from
// where and how much.
#pragma once

#include "lap_store.h"

namespace laps {
// Null, with a line in the log, if the area cannot be used.
Flash* area();
}  // namespace laps
