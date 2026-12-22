// Sends lap times to goggles (common/goggles.h) with the base station's own
// Wi-Fi radio, by ESP-NOW from the station interface, next to the hotspot on
// the same channel. The hotspot keeps its address.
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

constexpr uint8_t kChannel = 1;   // the Backpack's; the hotspot is on it too

// The next packet for this poll (Goggles::next, under the caller's lock).
using Next = bool (*)(uint32_t round, goggles::Uid* to, uint8_t* data, size_t* n);
void begin(Next next);
// From loop(), around every change of the Wi-Fi mode: stop() returns with
// nothing being sent; start() once the station interface is on.
void stop();
void start();
// The modem has just been given a poll that takes airMs on the air.
void polling(uint32_t airMs);
goggles::Radio state();

}  // namespace goggleRadio
