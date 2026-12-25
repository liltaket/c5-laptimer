// The scan's turns for the tasks below it (c5lt.h, task priorities).
#pragma once

#include <stdint.h>

namespace lend {
void begin();   // from the scan's task, before the first turn
// Between two scan cycles: once per kScanSliceUs the tasks below the scan that
// are ready run, for kLendUs at most. With none ready this returns at once.
void ifDue(int64_t& sliceStartUs);
}  // namespace lend
