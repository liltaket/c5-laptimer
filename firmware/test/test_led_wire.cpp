// The LED data line's waveform (src/led_wire.h), read back as the LEDs do.
#include <stdio.h>
#include <string.h>

#include "led_wire.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

int main() {
    using namespace ledwire;
    uint8_t data[256 + 3 * 17], wire[sizeof data * kSamples], got[sizeof data] = {};
    for (size_t i = 0; i < sizeof data; ++i) data[i] = (uint8_t)(i < 256 ? i : i * 37);
    encode(data, sizeof data, wire);
    const double ns = 1e9 / kSampleHz;
    size_t bit = 0;
    const size_t samples = sizeof wire * 8;
    auto high = [&](size_t s) { return wire[s / 8] >> (7 - s % 8) & 1; };
    for (size_t s = 0; s < samples;) {
        int h = 0, l = 0;
        while (s < samples && high(s)) ++h, ++s;
        while (s < samples && !high(s)) ++l, ++s;
        const bool one = h * ns > 500;
        // The limits of both data sheets (led_wire.h).
        CHECK(one ? h * ns >= 650 && h * ns <= 1000 : h * ns >= 300 && h * ns <= 350);
        CHECK(l * ns >= (one ? 1100 : 1550) && l * ns < 20000);
        CHECK((h + l) * ns >= 1750);
        if (one) got[bit / 8] |= (uint8_t)(0x80 >> bit % 8);
        ++bit;
    }
    CHECK(bit == 8 * sizeof data);
    CHECK(!memcmp(got, data, sizeof data));
    CHECK(240000000 % kSampleHz == 0);
    CHECK(bytes(17) == 357 && frameUs(17) == 893);
    printf("led wire: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
