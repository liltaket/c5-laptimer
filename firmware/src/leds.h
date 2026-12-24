// LEDs and buzzer (leds.cpp): what they show is decided in signals.h. The
// rest of the interface (Settings, pass, test) is in c5lt.h.
#pragma once

#include <stdint.h>

#include "signals.h"

namespace leds {
// The LapRF race state, from the scan task (laprf::Core::onRaceState):
// never blocks.
void raceState(uint8_t state);
// From race.cpp, any task: a round of the timer's own starts at startMs
// (milliseconds since boot), so the ring says get ready and turns green on
// time; or that round was called off. The start itself still comes with
// raceState(1), and nothing between a round's end and the next one's staging.
void raceStaged(uint32_t startMs);
void raceCalledOff();
// The LEDs fade to dark within a second and stay so: the timer restarts.
void fadeOut();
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

// Firmware update indicator: shows the updating scene (signals.h). In normal
// mode, call setUpdating(true/false) from any task. In update mode (where begin() does not run), call updateTick()
// between flash writes so no extra task is needed.
void setUpdating(bool on);
void updateTick();

// Whether the LEDs and the buzzer can show something now: they run and have
// power. Any task; as of the last kLookMs.
bool canShow();
// Being paired (signals.h, Pairing), whenever it changes, from any task:
// never blocks. row is only read with Pairing::Row. It shows until the next
// call.
void setPairing(sig::Pairing p, const sig::RowColour (&row)[sig::kRowColours]);

// Whose timer it is, while one of somebody else is near; None when it is alone
// again. The caller sees to it that it does not go back and forth. Any task,
// never blocks.
void setWhose(sig::Owner o);

// The lab (ledlab.cpp, signals.h): shown at once, from any task. It ends by
// itself kLabMs after the last lab(), or when the timer reaches kLabHotC.
constexpr float kLabHotC = 75;   // inside the temperature sensor's range (power.cpp: -10 to 80 C)
void lab(const sig::Lab& l);
void labOff();
struct LabStatus {
    bool on = false, limited = false, hot = false;   // hot: ended for the heat
    uint8_t level = 0;
    int estMa = 0, budgetMa = 0;   // estMa: what is shown now, lab or not
    uint32_t leftS = 0;
};
LabStatus labStatus();
}  // namespace leds
