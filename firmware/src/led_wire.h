// The LED data line (leds.cpp sends it): each data bit as kSamples samples of
// the line, sent by DMA at kSampleHz with no work for the CPU during a frame.
//
// The timing suits both LEDs on the line, by their data sheets (Xinglight):
//                          0 high      1 high       0 low     1 low     bit       latch
//   XL-1010RGBC-WS2812B-S  300 min     600 min      600 min   300 min   1200 min  80 us min
//   XL-4020RGBC-WS2812B    200-350     650-1000     1550 min  1100 min  1750 min  80 us
//   sent here              312.5       937.5        1875      1250      2187.5    kLatchUs
// (ns; a low may last 20 us at most on the first and 30 us on the second.)
// The LEDs tell a 0 from a 1 by the high time and pass on what follows their
// own 24 bits.
//
// No ESP-IDF here: test/test_led_wire.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ledwire {

constexpr uint32_t kSampleHz = 3200000;   // 240 MHz / 75, a whole divider: no jitter
constexpr int kSamples = 7, kHigh0 = 1, kHigh1 = 3;
// Low between frames: other versions of these LEDs need up to 280 us.
constexpr uint32_t kLatchUs = 320;

constexpr size_t bytes(int leds) { return (size_t)leds * 3 * kSamples; }
constexpr uint32_t frameUs(int leds) { return (uint32_t)(bytes(leds) * 8 * 1000000ull / kSampleHz) + 1; }

// The samples of n bytes of LED data, the first sample in the top bit;
// out has 7 bytes for each.
inline void encode(const uint8_t* data, size_t n, uint8_t* out) {
    for (size_t i = 0; i < n; ++i) {
        uint64_t samples = 0;
        for (int b = 7; b >= 0; --b) samples = samples << kSamples | (data[i] >> b & 1 ? 0x70 : 0x40);
        for (int k = kSamples - 1; k >= 0; --k) *out++ = (uint8_t)(samples >> (8 * k));
    }
}

}  // namespace ledwire
