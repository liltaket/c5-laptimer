#include "status_led.h"

#include <Arduino.h>

#include "esp_cpu.h"
#include "soc/gpio_struct.h"

namespace statusLed {
namespace {

constexpr uint8_t kPin = 21;
constexpr uint8_t kLevel = 24;          // of 255: bright enough indoors
constexpr uint32_t kBlinkMs = 250;      // on, then off
bool lit = false;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

// The LED's 24 bits: high for 0.8 us of 1.2 is a one, for 0.4 us a zero. 30 us
// with this core's interrupts off. The core's rgbLedWrite() brings in 18 kB of
// driver for it.
void IRAM_ATTR send(uint32_t rgb, uint32_t cyclesPerUs) {
    const uint32_t zero = cyclesPerUs * 4 / 10, one = cyclesPerUs * 8 / 10, bit = cyclesPerUs * 12 / 10;
    portENTER_CRITICAL(&lock);
    uint32_t at = esp_cpu_get_cycle_count();
    for (uint32_t m = 1u << 23; m; m >>= 1) {
        const uint32_t high = rgb & m ? one : zero;
        GPIO.out_w1ts = 1u << kPin;
        while (esp_cpu_get_cycle_count() - at < high) {}
        GPIO.out_w1tc = 1u << kPin;
        while (esp_cpu_get_cycle_count() - at < bit) {}
        at += bit;
    }
    portEXIT_CRITICAL(&lock);
}

void show(bool on) {
    lit = on;
    // The board's LED takes red first, not the usual WS2812 green first.
    send(on ? (uint32_t)kLevel << 8 | kLevel : 0, getCpuFrequencyMhz());
}

}  // namespace

void begin() {
    pinMode(kPin, OUTPUT);
    digitalWrite(kPin, LOW);
    delayMicroseconds(300);   // low this long: the LED takes the next bit as its first
    show(false);
}

void tick(uint32_t nowMs, bool updating) {
    bool on = updating && (nowMs / kBlinkMs) % 2 == 0;
    if (on != lit) show(on);
}

}  // namespace statusLed
