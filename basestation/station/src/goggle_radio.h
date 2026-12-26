// Sends lap times to goggles (common/goggles.h) with the base station's own
// Wi-Fi radio, by ESP-NOW from the station interface. That interface never
// joins a network and has none of its own: nobody can reach the base station
// through it.
//
// When: the modem's antenna is centimetres away, and while it receives, a
// transmission here could drown the timer's answer, 70 MHz up. While the
// modem sends a poll it hears nothing anyway, so the packets go then: the
// radio task tells of each poll, and a task of this file's own sends, so
// neither the link nor the web server waits for it.
//
// The interface has a pilot's UID as its address only while it sends to
// them: with it the radio also acknowledges what is sent to that address,
// and the pilot's own transmitter would miss what their goggles tell it.
#pragma once

#include <stdint.h>

#include "goggles.h"

namespace goggleRadio {

constexpr uint8_t kChannel = 1;   // the Backpack's

// The next packet for this poll (Goggles::next, under the caller's lock).
using Next = bool (*)(uint32_t round, goggles::Uid* to, uint8_t* data, size_t* n);
// Whether a receiver acknowledged it (Goggles::told). Not called for one that
// did not leave: state() says why.
using Told = void (*)(bool answered);
void begin(Next next, Told told);
// The Wi-Fi radio on or off, often from loop(), after Network.begin(). Off
// returns with nothing being sent. One that did not start is not tried again
// until it has been turned off: state() says why.
void turn(bool wanted);
// The modem has just been given a poll that takes airMs on the air.
void polling(uint32_t airMs);
goggles::Radio state();

}  // namespace goggleRadio
