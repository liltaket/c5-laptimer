// One task for the board's slow peripherals (periph.cpp): GPS, LoRa and the
// charger, instead of a task and stack each.
#pragma once

namespace periph {
// After power::begin(). Serves whatever has begun, in safe mode too.
void start();
}  // namespace periph
