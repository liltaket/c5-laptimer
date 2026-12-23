// The GPS receiver's NMEA sentences and time pulse, as data: fix, satellites,
// UTC, and the timer clock against the pulse. gps.cpp feeds it bytes from the
// UART and pulse times from the interrupt. UBX frames between the sentences
// (gps_ubx.h) are read for their acknowledgements.
//
// No ESP-IDF here: test/test_gps.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gps_ubx.h"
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
    bool havePosition = false;   // latDeg and lonDeg read
    double latDeg = 0, lonDeg = 0;   // north and east positive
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

// $xxGSA,mode,fix,12 x satellite,PDOP,HDOP,VDOP[,system]: one per system.
bool parseGsa(const char* line, int* used);

// $xxGSV,total,number,inView,4 x (satellite,elevation,azimuth,C/N0)[,signal].
// One set per system and signal; signal 0 lists satellites in view but not
// tracked (interface description UBX-21035062, 2.7.15).
struct Gsv {
    int system = -1;   // hw::Gnss from the talker ID; -1: another
    int number = 0;
    int inView = 0;
    int signal = -1;   // -1: no signal field (NMEA before 4.10)
};
bool parseGsv(const char* line, Gsv& out);

// The timer's microsecond clock (esp_timer) against the time pulse. Each
// pulse starts a UTC second; the RMC that follows names it.
class PpsClock {
public:
    static constexpr int64_t kSecondUs = 1000000;
    static constexpr int64_t kToleranceUs = 1000;   // a pulse 1 s +-1000 ppm after the last
    static constexpr int64_t kHoldUs = 3 * kSecondUs;   // mapping allowed this long after a pulse
    static constexpr int kMinIntervals = 4;            // before the drift is trusted
    // Without the pulse, or the fix, the last second that was locked is held.
    static constexpr int64_t kKeepUs = 20 * 60 * kSecondUs;
    static constexpr int kKeptPpm = 10;                // how much the drift may have changed meanwhile

    void pulse(int64_t timerUs);
    // A valid RMC at a whole second, received at receivedUs.
    void utcSecond(int64_t epochS, int64_t receivedUs);
    void setFix(bool fix);
    // Drift of the timer against the pulse, parts per million: positive
    // when the timer runs fast.
    bool ppm(float* out) const;
    bool locked(int64_t timerUs) const;
    // esp_timer microseconds -> UTC microseconds since 1970, while locked or
    // held. errorMs: how far off it may be.
    bool toUtcUs(int64_t timerUs, int64_t* utcUs, uint32_t* errorMs = nullptr) const;
    int64_t lastPulseUs() const { return lastPulseUs_; }

private:
    void keep(int64_t timerUs);

    bool havePulse_ = false, anchored_ = false, fix_ = false;
    int64_t lastPulseUs_ = 0;
    int intervals_ = 0;          // good intervals in a row
    float ppm_ = 0;
    int64_t anchorUs_ = 0, anchorUtcS_ = 0;
    bool haveKept_ = false;
    int64_t keptUs_ = 0, keptUtcS_ = 0;   // the last anchor that was locked
    float keptPpm_ = 0;
};

// Bytes from the receiver -> sentences -> state.
class Receiver {
public:
    void feed(const uint8_t* data, size_t n, int64_t nowUs);
    // A pulse seen by the interrupt: total count and the latest edge.
    void pulses(uint32_t count, int64_t lastUs);
    void snapshot(int64_t nowUs, hw::Gps& out) const;
    // The UART changed rate: what it was reading is garbage, not a bad link.
    void rateChanged();
    const PpsClock& clock() const { return clock_; }
    uint32_t sentences() const { return sentences_; }
    const ubx::Acks& acks() const { return acks_; }

private:
    void line(const char* text, int64_t nowUs);
    void ubxFrame();

    // What one fix cycle (RMC to RMC) reported: published at its end.
    struct Cycle {
        bool gsa = false;
        int used = 0;
        bool gsv[hw::kGnssCount] = {};
        int untracked[hw::kGnssCount] = {}, tracked[hw::kGnssCount] = {};
    };

    char line_[100] = {};
    size_t len_ = 0;
    bool overlong_ = false, inUbx_ = false;
    ubx::Reader ubx_;
    ubx::Acks acks_;
    uint32_t sentences_ = 0, bad_ = 0, pulses_ = 0;
    int64_t lastSentenceUs_ = 0, lastPulseUs_ = 0;
    Gga gga_;
    Rmc rmc_;
    Cycle cycle_;
    bool seenRmc_ = false;
    hw::Opt<int> used_, inView_, inViewBy_[hw::kGnssCount];   // the last whole cycle's
    PpsClock clock_;
};

}  // namespace nmea
