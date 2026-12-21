// The sun's elevation and the LEDs' full level by daylight (src/daylight.cpp).
#include <math.h>
#include <stdio.h>

#include "daylight.h"
#include "signals.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static float at(const char* utc, float lat, float lon) {
    int64_t t = 0;
    CHECK(daylight::parseUtc(utc, &t));
    return daylight::sunElevationDeg(t, lat, lon);
}

int main() {
    int64_t t = 0;
    CHECK(daylight::parseUtc("1970-01-01T00:00:00Z", &t) && t == 0);
    CHECK(daylight::parseUtc("2000-01-01T12:00:00Z", &t) && t == 946728000);
    CHECK(daylight::parseUtc("2026-12-19T20:11:55Z", &t) && t == 1797711115);
    CHECK(!daylight::parseUtc("", &t) && !daylight::parseUtc(nullptr, &t));
    CHECK(!daylight::parseUtc("2026-12-19T20:11:55", &t));
    CHECK(!daylight::parseUtc("2026-13-19T20:11:55Z", &t));
    CHECK(!daylight::parseUtc("2026-12-19T20:11:55Zx", &t));

    // Equinox noon at Greenwich: 90 - 51.48 (the sun near the equator).
    CHECK(fabsf(at("2026-03-20T12:07:00Z", 51.48f, 0) - 38.5f) < 1);
    // Solstices at noon on the equator, the sun at the tropics: 90 - 23.44.
    CHECK(fabsf(at("2026-06-21T12:02:00Z", 0, 0) - 66.6f) < 1);
    CHECK(fabsf(at("2026-12-21T11:58:00Z", 0, 0) - 66.6f) < 1);
    // Longitude moves noon: 90 degrees east is noon six hours earlier.
    CHECK(fabsf(at("2026-03-20T06:07:00Z", 51.48f, 90) - 38.5f) < 1);
    // Midnight is dark, and a midsummer midnight at 70 N is not.
    CHECK(at("2026-03-20T00:07:00Z", 51.48f, 0) < -30);
    CHECK(at("2026-06-21T00:02:00Z", 70, 0) > 0);

    using daylight::maxLevel;
    CHECK(maxLevel(true, false, -90) == sig::kMaxLevelPoe);   // no time or position: day
    CHECK(maxLevel(false, false, -90) == sig::kMaxLevel);
    CHECK(maxLevel(true, true, 30) == sig::kMaxLevelPoe);
    CHECK(maxLevel(true, true, -20) == sig::kNightLevelPoe);
    CHECK(maxLevel(false, true, -20) == sig::kNightLevel);
    CHECK(maxLevel(true, true, 0) == (sig::kMaxLevelPoe + sig::kNightLevelPoe) / 2);
    int last = 0;
    for (float e = -10; e <= 10; e += 0.25f) {   // rising with the sun, never past the ends
        int l = maxLevel(true, true, e);
        CHECK(l >= last && l >= sig::kNightLevelPoe && l <= sig::kMaxLevelPoe);
        last = l;
    }
    printf("test_daylight: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
