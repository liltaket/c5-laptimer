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

// The system a talker ID names (interface description UBX-21035062, 2.5.1).
int systemOf(const char* line) {
    static const struct {
        char id[3];
        int system;
    } kTalkers[] = {{"GP", hw::kGps}, {"GA", hw::kGalileo}, {"GB", hw::kBeidou}, {"GQ", hw::kQzss}, {"GL", hw::kGlonass}};
    for (const auto& t : kTalkers)
        if (line[1] == t.id[0] && line[2] == t.id[1]) return t.system;
    return -1;
}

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

// "ddmm.mmmm" (degreeDigits 2) or "dddmm.mmmm" (3) and its hemisphere
// letter, as degrees; false if either is missing or out of range.
bool angle(const char* f, int degreeDigits, const char* hemi, char positive, char negative, double maxDeg,
           double* out) {
    if (empty(f) || empty(hemi) || !digits(f, degreeDigits + 2) || (*hemi != positive && *hemi != negative))
        return false;
    int deg = 0;
    for (int i = 0; i < degreeDigits; ++i) deg = deg * 10 + (f[i] - '0');
    char* end = nullptr;
    double min = strtod(f + degreeDigits, &end);
    if (end == f + degreeDigits || (*end != ',' && *end != '*' && *end) || min >= 60) return false;
    double v = deg + min / 60;
    if (v > maxDeg) return false;
    *out = *hemi == positive ? v : -v;
    return true;
}

bool parseGga(const char* line, Gga& out) {
    if (!is(line, "GGA")) return false;
    const char* q = field(line, 6);
    const char* n = field(line, 7);
    if (!q || !n) return false;
    out.quality = empty(q) ? 0 : atoi(q);
    out.used = empty(n) ? 0 : atoi(n);
    out.havePosition = angle(field(line, 2), 2, field(line, 3), 'N', 'S', 90, &out.latDeg) &&
                       angle(field(line, 4), 3, field(line, 5), 'E', 'W', 180, &out.lonDeg);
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

bool parseGsa(const char* line, int* used) {
    if (!is(line, "GSA") || !field(line, 15)) return false;
    int n = 0;
    for (int i = 3; i <= 14; ++i) n += !empty(field(line, i));
    *used = n;
    return true;
}

bool parseGsv(const char* line, Gsv& out) {
    if (!is(line, "GSV")) return false;
    const char* num = field(line, 2);
    const char* view = field(line, 3);
    if (empty(num) || empty(view)) return false;
    int fields = 0;   // after the name
    for (const char* p = line; *p && *p != '*'; ++p) fields += *p == ',';
    Gsv g;
    g.system = systemOf(line);
    g.number = atoi(num);
    g.inView = atoi(view);
    // Three counts, four fields a satellite, and the signal if one is left.
    if ((fields - 3) % 4 == 1) {
        const char* sig = field(line, fields);
        if (!empty(sig)) g.signal = (int)strtol(sig, nullptr, 16);
    }
    out = g;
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
                keep(timerUs);
            }
        } else {
            intervals_ = 0;
            anchored_ = false;
        }
    }
    havePulse_ = true;
    lastPulseUs_ = timerUs;
}

void PpsClock::keep(int64_t timerUs) {
    if (locked(timerUs)) haveKept_ = true, keptUs_ = anchorUs_, keptUtcS_ = anchorUtcS_, keptPpm_ = ppm_;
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
    keep(receivedUs);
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

bool PpsClock::toUtcUs(int64_t timerUs, int64_t* utcUs, uint32_t* errorMs) const {
    const bool lock = locked(timerUs);
    const int64_t dt = timerUs - (lock ? anchorUs_ : keptUs_);
    if (!lock && (!haveKept_ || dt <= -kHoldUs || dt >= kKeepUs)) return false;
    // A timer fast by ppm counts ppm extra microseconds per second.
    int64_t correction = (int64_t)((double)dt * (double)(lock ? ppm_ : keptPpm_) / 1e6);
    *utcUs = (lock ? anchorUtcS_ : keptUtcS_) * kSecondUs + dt - correction;
    if (errorMs) *errorMs = 1 + (lock || dt < 0 ? 0 : (uint32_t)(dt * kKeptPpm / 1000000000));
    return true;
}

// ---- Receiver ----

void Receiver::feed(const uint8_t* data, size_t n, int64_t nowUs) {
    for (size_t i = 0; i < n; ++i) {
        uint8_t b = data[i];
        if (inUbx_) {
            ubx::Reader::Got got = ubx_.push(b);
            if (got == ubx::Reader::Got::More) continue;
            inUbx_ = false;
            if (got == ubx::Reader::Got::Frame) {
                ubxFrame();
                continue;
            }
            ++bad_;
            if (b != '$') continue;   // else it starts the next sentence
        } else if (b == ubx::kSync1) {
            if (len_ || overlong_) ++bad_;   // a sentence cut off by the frame
            len_ = 0;
            overlong_ = false;
            ubx_.start();
            inUbx_ = true;
            continue;
        }
        char c = (char)b;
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
    Gsv gsv;
    int used;
    if (parseRmc(text, rmc)) {
        // A fix cycle starts with RMC: the one before is complete. A count
        // its sentences did not bring is unknown, not 0.
        if (seenRmc_) {
            used_ = hw::Opt<int>();
            if (cycle_.gsa) used_.set(cycle_.used);
            inView_ = hw::Opt<int>();
            for (int s = 0; s < hw::kGnssCount; ++s) {
                inViewBy_[s] = hw::Opt<int>();
                if (!cycle_.gsv[s]) continue;
                inViewBy_[s].set(cycle_.untracked[s] + cycle_.tracked[s]);
                inView_.set((inView_.known ? inView_.value : 0) + inViewBy_[s].value);
            }
        }
        cycle_ = Cycle();
        seenRmc_ = true;
        rmc_ = rmc;
        clock_.setFix(rmc.valid && gga_.quality > 0);
        if (rmc.valid && rmc.haveTime && rmc.haveDate && rmc.centis == 0) clock_.utcSecond(rmc.epochS(), nowUs);
    } else if (parseGga(text, gga)) {
        gga_ = gga;
        clock_.setFix(rmc_.valid && gga.quality > 0);
    } else if (parseGsa(text, &used)) {
        cycle_.gsa = true;
        cycle_.used += used;
    } else if (parseGsv(text, gsv)) {
        // A set's first message has its count. Each tracked signal lists the
        // same satellites; signal 0 the ones in view but not tracked.
        int s = gsv.system;
        if (gsv.number != 1 || s < 0) return;
        cycle_.gsv[s] = true;
        if (gsv.signal == 0) cycle_.untracked[s] += gsv.inView;
        else if (gsv.inView > cycle_.tracked[s]) cycle_.tracked[s] = gsv.inView;
    }
}

void Receiver::ubxFrame() {
    uint8_t id = ubx_.id();
    if (ubx_.cls() != ubx::kClassAck || ubx_.length() != 2 || (id != ubx::kIdAck && id != ubx::kIdNak)) return;
    ++acks_.count;
    acks_.cls = ubx_.payload()[0];
    acks_.id = ubx_.payload()[1];
    acks_.ack = id == ubx::kIdAck;
}

void Receiver::rateChanged() {
    len_ = 0;
    overlong_ = inUbx_ = false;
    bad_ = 0;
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
    out.sats = used_.known ? used_.value : gga_.used;
    if (out.fix && gga_.havePosition) {
        out.latDeg.set((float)gga_.latDeg);
        out.lonDeg.set((float)gga_.lonDeg);
    }
    out.inView = inView_;
    for (int s = 0; s < hw::kGnssCount; ++s) out.inViewBy[s] = inViewBy_[s];
    out.badSentences = bad_;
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
