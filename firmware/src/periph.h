// One task for the board's slow peripherals (periph.cpp): GPS and the
// charger, instead of a task and stack each. LoRa has its own (lora.cpp).
#pragma once

namespace periph {
// After power::begin(). Serves whatever has begun, in safe mode too.
void start();
}  // namespace periph
