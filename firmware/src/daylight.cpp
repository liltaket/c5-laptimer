#include "daylight.h"

#include <math.h>

#include "signals.h"

namespace daylight {
namespace {

constexpr double kRad = M_PI / 180;

// Days from 1970-01-01 to y-m-d (proleptic Gregorian).
int64_t daysFromCivil(int y, int m, int d) {
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + doe - 719468;
}

bool digits(const char* s, int n, int* out) {
    int v = 0;
    for (int i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return true;
}

}  // namespace

bool parseUtc(const char* s, int64_t* unixS) {
    int y, mo, d, h, mi, se;
    if (!s || !digits(s, 4, &y) || s[4] != '-' || !digits(s + 5, 2, &mo) || s[7] != '-' || !digits(s + 8, 2, &d) ||
        s[10] != 'T' || !digits(s + 11, 2, &h) || s[13] != ':' || !digits(s + 14, 2, &mi) || s[16] != ':' ||
        !digits(s + 17, 2, &se) || s[19] != 'Z' || s[20])
        return false;
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || se > 60) return false;
    *unixS = daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + se;
    return true;
}

float sunElevationDeg(int64_t unixS, float latDeg, float lonDeg) {
    double n = (unixS - 946728000) / 86400.0;   // days from J2000.0 (2000-01-01 12:00 UTC)
    double g = fmod(357.528 + 0.9856003 * n, 360) * kRad;        // mean anomaly
    double q = fmod(280.460 + 0.9856474 * n, 360);               // mean longitude, degrees
    double lambda = (q + 1.915 * sin(g) + 0.020 * sin(2 * g)) * kRad;   // ecliptic longitude
    double eps = (23.439 - 0.0000004 * n) * kRad;                // obliquity
    double ra = atan2(cos(eps) * sin(lambda), cos(lambda));
    double dec = asin(sin(eps) * sin(lambda));
    double gmst = fmod(280.46061837 + 360.98564736629 * n, 360);   // degrees
    double ha = (gmst + lonDeg) * kRad - ra;
    double lat = latDeg * kRad;
    return (float)(asin(sin(lat) * sin(dec) + cos(lat) * cos(dec) * cos(ha)) / kRad);
}

int maxLevel(bool poe, bool sunKnown, float elevationDeg) {
    int day = poe ? sig::kMaxLevelPoe : sig::kMaxLevel, night = poe ? sig::kNightLevelPoe : sig::kNightLevel;
    if (!sunKnown || elevationDeg >= kTwilightDeg) return day;
    if (elevationDeg <= -kTwilightDeg) return night;
    return night + (int)((day - night) * (elevationDeg + kTwilightDeg) / (2 * kTwilightDeg));
}

}  // namespace daylight
