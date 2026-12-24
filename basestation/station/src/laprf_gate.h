// The base station as a LapRF 8-Way for LiveTime and other scoring programs:
// TCP 5403 on the USB network. It is the timer's own LapRF core
// (firmware/src/laprf_usb.h) with no receiver: the passes come from the
// timer over the gate link (every pass made since the
// client connected, however late the link brings it), the seats are kept the
// same on both sides, whichever side changes them, and the client's race
// goes to the timer, which stays awake and takes no update while it runs
// (rules in common/laprf_bridge.h).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base_link.h"

namespace laprfGate {

// After Network.begin().
void begin(base::Link& link);
// From loop(), as often as it runs.
void loop(uint32_t nowMs, bool other = false);   // other: the link is another timer's for a moment, not the client's
// For /api/station: the client and the passes reported, as a JSON object.
size_t describe(char* out, size_t cap);

}  // namespace laprfGate
