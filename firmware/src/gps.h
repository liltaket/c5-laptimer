// SAM-M10Q GPS: UART1 and the time pulse (gps.cpp). Read by the board's
// peripheral task (periph.cpp); data model in gps_nmea.h.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "hw_json.h"
#include "power_plan.h"

namespace gps {
void begin();
// The peripheral task: reads what the UART holds, never waits. want: awake or
// in software standby (after which it is found and set up anew, about a second
// to a fix after a short one: hot start).
void poll(int64_t nowUs, plan::Gps want);
void snapshot(hw::Gps& out);
// esp_timer microseconds -> UTC microseconds since 1970, while the time pulse
// is locked to a fix or that is held (PpsClock). For dates, never for laps.
bool toUtcUs(int64_t timerUs, int64_t* utcUs, uint32_t* errorMs = nullptr);
size_t describe(char* out, size_t cap);
}  // namespace gps
