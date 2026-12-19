// One task for the board's slow peripherals (periph.cpp), instead of a task
// and stack each: GPS and the charger.
#pragma once

namespace periph {
// After power::begin(). Serves whatever has begun, in safe mode too.
void start();
}  // namespace periph
