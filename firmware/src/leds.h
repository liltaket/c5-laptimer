// LEDs and buzzer (leds.cpp): what they show is decided in signals.h. The
// rest of the interface (Settings, pass, test) is in c5lt.h.
#pragma once

#include <stdint.h>

#include "signals.h"

namespace leds {
// The LapRF race state, from the scan task (laprf::Core::onRaceState):
// never blocks.
void raceState(uint8_t state);
// POST /api/hw/test: three tones whatever the beep setting; a walk over the
// LEDs in order (signals.h).
void selfTestBuzzer();
void selfTestLeds();
// Set by power saving, from any task, also before begin() or without it
// (safe mode): it only stores the mode; never blocks. All by default. Off:
// nothing is drawn, so the 5 V rail may be cut; turn it on again before
// leaving Off. signals.h says what EventsOnly shows.
using Lights = sig::Lights;
void setLights(Lights l);
}  // namespace leds
