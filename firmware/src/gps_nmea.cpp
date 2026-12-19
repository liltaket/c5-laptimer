#include "gps_nmea.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace nmea {
namespace {

bool digits(const char* p, int n) {
    for (int i = 0; i < n; ++i)
        if (p[i] < '0' || p[i] > '9') return false;
    return true;
}

int two(const char* p) { return (p[0] - '0') * 10 + (p[1] - '0'); }

// The sentence type after the talker ("$GNRMC" -> RMC).
bool is(const char* line, const char* type) { return strlen(line) > 6 && !strncmp(line + 3, type, 3) && line[6] == ','; }

// An empty or missing field.
bool empty(const char* f) { return !f || *f == ',' || *f == '*' || !*f; }

}  // namespace

bool checksumOk(const char* line) {
    if (line[0] != '$') return false;
    const char* star = strchr(line, '*');
    if (!star || !star[1] || !star[2] || star[3]) return false;
    uint8_t x = 0;
    for (const char* p = line + 1; p < star; ++p) x ^= (uint8_t)*p;
    char hex[3] = {star[1], star[2], 0};
    char* end = nullptr;
    long v = strtol(hex, &end, 16);
    return end == hex + 2 && (uint8_t)v == x;
}

const char* field(const char* line, int n) {
    const char* p = line;
    for (int i = 0; i < n; ++i) {
        p = strchr(p, ',');
        if (!p) return nullptr;
        ++p;
    }
    return p;
}

int64_t daysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

int64_t Rmc::epochS() const {
    return daysFromCivil(year, (unsigned)month, (unsigned)day) * 86400 + hour * 3600 + minute * 60 + second;
}

bool parseGga(const char* line, Gga& out) {
    if (!is(line, "GGA")) return false;
    const char* q = field(line, 6);
    const char* n = field(line, 7);
    if (!q || !n) return false;
    out.quality = empty(q) ? 0 : atoi(q);
    out.used = empty(n) ? 0 : atoi(n);
    return true;
}

bool parseRmc(const char* line, Rmc& out) {
    if (!is(line, "RMC")) return false;
    const char* t = field(line, 1);
    const char* s = field(line, 2);
    const char* d = field(line, 9);
    if (!t || !s || !d) return false;
    Rmc r;
    r.valid = *s == 'A';
    if (digits(t, 6)) {
        r.hour = two(t), r.minute = two(t + 2), r.second = two(t + 4);
        r.centis = t[6] == '.' && digits(t + 7, 2) ? two(t + 7) : 0;
        r.haveTime = r.hour < 24 && r.minute < 60 && r.second < 61;
    }
    if (digits(d, 6)) {
        r.day = two(d), r.month = two(d + 2), r.year = 2000 + two(d + 4);
        r.haveDate = r.day >= 1 && r.day <= 31 && r.month >= 1 && r.month <= 12;
    }
    out = r;
    return true;
}

bool parseGsv(const char* line, int* number, int* inView) {
    if (!is(line, "GSV")) return false;
    const char* num = field(line, 2);
    const char* view = field(line, 3);
    if (empty(num) || empty(view)) return false;
    *number = atoi(num);
    *inView = atoi(view);
    return true;
}

// ---- PpsClock ----

void PpsClock::pulse(int64_t timerUs) {
    if (havePulse_) {
        int64_t dt = timerUs - lastPulseUs_;
        int64_t n = (dt + kSecondUs / 2) / kSecondUs;   // seconds since the last (pulses can be missed)
        int64_t err = dt - n * kSecondUs;
        if (n >= 1 && n <= 10 && err >= -kToleranceUs * n && err <= kToleranceUs * n) {
            float sample = (float)err / (float)n;   // microseconds per second = ppm
            ppm_ = intervals_ ? ppm_ + (sample - ppm_) / 8 : sample;
            ++intervals_;
            if (anchored_) {
                anchorUs_ = timerUs;
                anchorUtcS_ += n;
            }
        } else {
            intervals_ = 0;
            anchored_ = false;
        }
    }
    havePulse_ = true;
    lastPulseUs_ = timerUs;
}

void PpsClock::utcSecond(int64_t epochS, int64_t receivedUs) {
    if (!havePulse_) return;
    int64_t since = receivedUs - lastPulseUs_;
    if (since < 0 || since >= kSecondUs) {
        anchored_ = false;   // no pulse for this second
        return;
    }
    anchored_ = true;
    anchorUs_ = lastPulseUs_;
    anchorUtcS_ = epochS;
}

void PpsClock::setFix(bool fix) {
    fix_ = fix;
    if (!fix) anchored_ = false;
}

bool PpsClock::ppm(float* out) const {
    if (intervals_ < kMinIntervals) return false;
    *out = ppm_;
    return true;
}

bool PpsClock::locked(int64_t timerUs) const {
    int64_t age = timerUs - anchorUs_;
    return fix_ && anchored_ && intervals_ >= kMinIntervals && age > -kHoldUs && age < kHoldUs;
}

bool PpsClock::toUtcUs(int64_t timerUs, int64_t* utcUs) const {
    if (!locked(timerUs)) return false;
    int64_t dt = timerUs - anchorUs_;
    // A timer fast by ppm counts ppm extra microseconds per second.
    int64_t correction = (int64_t)((double)dt * (double)ppm_ / 1e6);
    *utcUs = anchorUtcS_ * kSecondUs + dt - correction;
    return true;
}

// ---- Receiver ----

void Receiver::feed(const uint8_t* data, size_t n, int64_t nowUs) {
    for (size_t i = 0; i < n; ++i) {
        char c = (char)data[i];
        if (c == '$') {
            if (len_ || overlong_) ++bad_;   // a sentence cut off by the next
            len_ = 0;
            overlong_ = false;
        }
        if (c == '\r' || c == '\n') {
            if (overlong_) ++bad_;
            if (len_ && !overlong_) {
                line_[len_] = 0;
                line(line_, nowUs);
            }
            len_ = 0;
            overlong_ = false;
        } else if (overlong_) {
            // dropped up to the next '$' or line end
        } else if (len_ < sizeof line_ - 1) {
            line_[len_++] = c;
        } else {
            overlong_ = true;
            len_ = 0;
        }
    }
}

void Receiver::line(const char* text, int64_t nowUs) {
    if (!checksumOk(text)) {
        ++bad_;
        return;
    }
    ++sentences_;
    lastSentenceUs_ = nowUs;
    Rmc rmc;
    Gga gga;
    int number, view;
    if (parseRmc(text, rmc)) {
        // A fix cycle starts with RMC: the GSV sum of the last one is complete.
        if (seenRmc_) inView_ = gsvSum_;
        gsvSum_ = 0;
        seenRmc_ = true;
        rmc_ = rmc;
        clock_.setFix(rmc.valid && gga_.quality > 0);
        if (rmc.valid && rmc.haveTime && rmc.haveDate && rmc.centis == 0) clock_.utcSecond(rmc.epochS(), nowUs);
    } else if (parseGga(text, gga)) {
        gga_ = gga;
        clock_.setFix(rmc_.valid && gga.quality > 0);
    } else if (parseGsv(text, &number, &view)) {
        if (number == 1) gsvSum_ += view;   // each system's first message
    }
}

void Receiver::pulses(uint32_t count, int64_t lastUs) {
    if (count == pulses_) return;
    pulses_ = count;
    lastPulseUs_ = lastUs;
    clock_.pulse(lastUs);
}

void Receiver::snapshot(int64_t nowUs, hw::Gps& out) const {
    out = hw::Gps();
    out.fix = gga_.quality > 0 && rmc_.valid;
    out.sats = gga_.used;
    out.inView = inView_;
    if (rmc_.haveTime && rmc_.haveDate)
        snprintf(out.utc, sizeof out.utc, "%04u-%02u-%02uT%02u:%02u:%02uZ", (unsigned)rmc_.year % 10000u,
                 (unsigned)rmc_.month % 100u, (unsigned)rmc_.day % 100u, (unsigned)rmc_.hour % 100u,
                 (unsigned)rmc_.minute % 100u, (unsigned)rmc_.second % 100u);
    out.pps = pulses_;
    if (pulses_) out.ppsAgeMs.set((uint32_t)((nowUs - lastPulseUs_) / 1000));
    if (sentences_) out.nmeaAgeMs.set((uint32_t)((nowUs - lastSentenceUs_) / 1000));
    float ppm;
    if (out.fix && clock_.ppm(&ppm)) out.ppm.set(ppm);
}

}  // namespace nmea
