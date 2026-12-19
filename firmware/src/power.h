// BQ25895 charger and PoE sense (power.cpp); data model and cut-off in
// power_logic.h.
#pragma once

#include <stddef.h>

#include "hw_json.h"

namespace power {
void begin();
void poll();   // periph task, every 2 s: limits, a reading, the cut-off
void snapshot(hw::Power& out);
bool lowBattery();
float poeVolts();
size_t describe(char* out, size_t cap);
}  // namespace power
