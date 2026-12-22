// The time of day from a time server, when the timer's cable has internet
// (ntp_logic.h): the server the router names, else a public one. For the
// dates of rounds and exports only (wall_time.h), never for laps.
#pragma once

#include <stdint.h>

namespace ntp {

void begin();   // before Ethernet starts: the router is asked for a server
// Now and then, from the Ethernet task. address: the timer's own, 0 without
// one or without a router. Asks in a task of its own, which ends after.
void step(int64_t nowUs, uint32_t address);
// The time at nowUs and how far off it can be, once a server has answered.
bool utc(int64_t nowUs, int64_t* utcMs, uint32_t* errorMs);

}  // namespace ntp
