#include "status_led.h"

#include <Arduino.h>

namespace statusLed {
namespace {

constexpr uint8_t kPin = 21;
constexpr uint8_t kLevel = 24;          // of 255: bright enough indoors
constexpr uint32_t kBlinkMs = 250;      // on, then off
bool lit = false;

void show(bool on) {
    lit = on;
    // The board's LED takes red first, not the usual WS2812 green first.
    rgbLedWriteOrdered(kPin, LED_COLOR_ORDER_RGB, 0, on ? kLevel : 0, on ? kLevel : 0);
}

}  // namespace

void begin() { show(false); }

void tick(uint32_t nowMs, bool updating) {
    bool on = updating && (nowMs / kBlinkMs) % 2 == 0;
    if (on != lit) show(on);
}

}  // namespace statusLed
