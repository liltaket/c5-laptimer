// How bright the LEDs may be by daylight: the sun's elevation from the GPS
// time and position, and the LEDs' full level from it (signals.h has the
// day and night levels). Without both time and position it is day.
//
// No ESP-IDF here: test/test_daylight.cpp.
#pragma once

#include <stdint.h>

namespace daylight {

// Day at and above this elevation, night at and below its negative; the
// level goes linearly between them (civil twilight is -6).
constexpr float kTwilightDeg = 6;

// "2026-12-19T20:11:55Z" -> seconds since 1970; false if it is not that.
bool parseUtc(const char* s, int64_t* unixS);
// Degrees above the horizon, to about a degree (the low-precision
// formulas of the Astronomical Almanac).
float sunElevationDeg(int64_t unixS, float latDeg, float lonDeg);
// The LEDs' full level: kMaxLevel/kNightLevel, or the PoE pair.
int maxLevel(bool poe, bool sunKnown, float elevationDeg);

}  // namespace daylight
