// LEDs and buzzer (leds.cpp): what they show is decided in signals.h. The
// rest of the interface (Settings, pass, test) is in c5lt.h.
#pragma once

#include <stdint.h>

namespace leds {
// The LapRF race state, from the scan task (laprf::Core::onRaceState):
// never blocks.
void raceState(uint8_t state);
// POST /api/hw/test: three tones whatever the beep setting; a colour chase.
void selfTestBuzzer();
void selfTestLeds();
}  // namespace leds
