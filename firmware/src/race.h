// The race the timer runs, started and stopped by a base station over LoRa
// (lora.cpp) or by its own page (webui.cpp): stopped, waiting for the start,
// or running since a start time on the timer's clock. States as gate::Race.
#pragma once

#include <stdint.h>

namespace race {
bool begin();   // before lora::begin() and the web server
// The start delayMs from now: the start signal (LEDs) comes at that time,
// from a timer, not at the next poll. False if it cannot be timed.
bool start(uint16_t delayMs);
void stop();
// The state and the start time in milliseconds since boot (0 before a start).
void snapshot(uint8_t* state, uint32_t* startMs);
}  // namespace race
