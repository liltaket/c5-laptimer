// The RGB LED on the base station board (Waveshare ESP32-S3-Zero, WS2812 on
// GPIO21): it blinks cyan while the timer's or the base station's own firmware
// is being updated, and is dark otherwise.
#pragma once

#include <stdint.h>

namespace statusLed {

void begin();
// Call often; updating: an update is under way.
void tick(uint32_t nowMs, bool updating);

}  // namespace statusLed
