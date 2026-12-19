// The GPS receiver's NMEA sentences and time pulse, as data: fix, satellites,
// UTC, and the timer clock against the pulse. gps.cpp feeds it bytes from the
// UART and pulse times from the interrupt.
//
// No ESP-IDF here: test/test_gps.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "hw_json.h"

namespace nmea {

// "$...*HH" with a matching XOR checksum.
bool checksumOk(const char* line);
// Pointer to field n (0 = the sentence name), or nullptr.
const char* field(const char* line, int n);
// Days since 1970-01-01 of a Gregorian date.
int64_t daysFromCivil(int y, unsigned m, unsigned d);

struct Gga {
    int quality = 0;   // 0 no fix, 1 GPS, 2 DGPS, ...
    int used = 0;
};
bool parseGga(const char* line, Gga& out);

struct Rmc {
    bool valid = false;    // status A
    bool haveTime = false, haveDate = false;
    int hour = 0, minute = 0, second = 0, centis = 0;
    int year = 0, month = 0, day = 0;
    int64_t epochS() const;   // needs haveTime and haveDate
};
bool parseRmc(const char* line, Rmc& out);

// $xxGSV,total,number,inView,...
bool parseGsv(const char* line, int* number, int* inView);

// The timer's microsecond clock (esp_timer) against the time pulse. Each
// pulse starts a UTC second; the RMC that follows names it.
class PpsClock {
public:
    static constexpr int64_t kSecondUs = 1000000;
    static constexpr int64_t kToleranceUs = 1000;   // a pulse 1 s +-1000 ppm after the last
    static constexpr int64_t kHoldUs = 3 * kSecondUs;   // mapping allowed this long after a pulse
    static constexpr int kMinIntervals = 4;            // before the drift is trusted

    void pulse(int64_t timerUs);
    // A valid RMC at a whole second, received at receivedUs.
    void utcSecond(int64_t epochS, int64_t receivedUs);
    void setFix(bool fix);
    // Drift of the timer against the pulse, parts per million: positive
    // when the timer runs fast.
    bool ppm(float* out) const;
    bool locked(int64_t timerUs) const;
    // esp_timer microseconds -> UTC microseconds since 1970, while locked.
    bool toUtcUs(int64_t timerUs, int64_t* utcUs) const;
    int64_t lastPulseUs() const { return lastPulseUs_; }

private:
    bool havePulse_ = false, anchored_ = false, fix_ = false;
    int64_t lastPulseUs_ = 0;
    int intervals_ = 0;          // good intervals in a row
    float ppm_ = 0;
    int64_t anchorUs_ = 0, anchorUtcS_ = 0;
};

// Bytes from the receiver -> sentences -> state.
class Receiver {
public:
    void feed(const uint8_t* data, size_t n, int64_t nowUs);
    // A pulse seen by the interrupt: total count and the latest edge.
    void pulses(uint32_t count, int64_t lastUs);
    void snapshot(int64_t nowUs, hw::Gps& out) const;
    const PpsClock& clock() const { return clock_; }
    uint32_t sentences() const { return sentences_; }
    uint32_t bad() const { return bad_; }

private:
    void line(const char* text, int64_t nowUs);

    char line_[100] = {};
    size_t len_ = 0;
    bool overlong_ = false;
    uint32_t sentences_ = 0, bad_ = 0, pulses_ = 0;
    int64_t lastSentenceUs_ = 0, lastPulseUs_ = 0;
    Gga gga_;
    Rmc rmc_;
    int gsvSum_ = 0, inView_ = 0;
    bool seenRmc_ = false;
    PpsClock clock_;
};

}  // namespace nmea
