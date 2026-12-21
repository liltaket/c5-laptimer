// SAM-M10Q GPS: UART1 and the time pulse (gps.cpp). Read by the board's
// peripheral task (periph.cpp); data model in gps_nmea.h.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "hw_json.h"

namespace gps {
void begin();
void poll(int64_t nowUs);   // periph task: reads what the UART holds, never waits
void snapshot(hw::Gps& out);
// Rest (rest.cpp), from any task: software standby at the next poll, and
// awake again (found and set up anew, about a second to a fix after a short
// rest: hot start). Never blocks.
void setAsleep(bool asleep);
// esp_timer microseconds -> UTC microseconds since 1970 while the time pulse
// is locked to a fix. Not used for laps yet.
bool toUtcUs(int64_t timerUs, int64_t* utcUs);
size_t describe(char* out, size_t cap);
}  // namespace gps
