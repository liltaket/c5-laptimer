// Rest on battery (rules: rest_logic.h). The scan task asks step() before
// each scan cycle; while it rests it calls look() instead, which powers the
// 5 GHz radio up for one reading of each seat, down again, and sleeps until
// the next look. The lights go off (only the events with a low battery).
#pragma once

#include <stdint.h>

#include "laprf_usb.h"
#include "scan_core.h"

namespace rest {
// Scan task only. True: rest now (look() instead of a scan cycle).
bool step(int64_t nowUs, bool raceRunning);
// A pass or a command (scan task): awake at once, and the wait starts again.
void activity(int64_t nowUs);
// One look at the enabled seats, then sleeps until the next look.
void look(scan::Core& scan, const laprf::Core& core);
// Whether it rests now: the levels stand still then. Any task.
bool active();
}  // namespace rest
