// Small pure functions shared by the firmware and the PC tests.
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace logic {

// dB from the band-power meter -> 0..1023, the scale of the C5MK firmware:
// -10 dB is 0, 16 counts per dB.
inline int rssiFromDb(float db) {
    float v = (db + 10.0f) * (1023.0f / 63.75f);
    if (v < 0) return 0;
    if (v > 1023) return 1023;
    return (int)(v + 0.5f);
}

// Gate pass detection, the same rules as the LapRF endpoint in
// liltaket/esp32-c5-laprf-timer (laprf_usb.cpp): a pass starts above the
// threshold, ends 40 counts below it, and is timed at the middle of the peak.
class PassDetector {
public:
    void start(int threshold, uint32_t minLapMs) {
        *this = PassDetector();
        threshold_ = threshold;
        minLapUs_ = (uint64_t)minLapMs * 1000;
    }
    // True when a pass has just completed.
    bool sample(int rssi, uint64_t us) {
        int exit = threshold_ > 40 ? threshold_ - 40 : 0;
        if (crossing_) {
            if (rssi > peak_) {
                peak_ = rssi;
                firstUs_ = lastUs_ = us;
            } else if (rssi == peak_) {
                lastUs_ = us;
            }
            if (rssi > exit) return false;
            crossing_ = false;
            armed_ = true;
            uint64_t at = firstUs_ + (lastUs_ - firstUs_) / 2;
            if (passes_ && at - passUs_ < minLapUs_) return false;
            lapUs_ = passes_ ? at - passUs_ : 0;
            passUs_ = at;
            passPeak_ = peak_;
            ++passes_;
            return true;
        }
        if (rssi <= exit) {
            armed_ = true;
        } else if (rssi > threshold_) {
            if (armed_) {
                crossing_ = true;
                peak_ = rssi;
                firstUs_ = lastUs_ = us;
            }
            armed_ = false;
        }
        return false;
    }
    uint32_t passes() const { return passes_; }
    uint64_t lapUs() const { return lapUs_; }
    int peak() const { return passPeak_; }

private:
    int threshold_ = 800, peak_ = 0, passPeak_ = 0;
    bool crossing_ = false, armed_ = false;
    uint32_t passes_ = 0;
    uint64_t minLapUs_ = 1000000, firstUs_ = 0, lastUs_ = 0, passUs_ = 0, lapUs_ = 0;
};

// "$....*HH" with a matching XOR checksum.
inline bool nmeaValid(const char* line) {
    if (line[0] != '$') return false;
    const char* star = strchr(line, '*');
    if (!star || !star[1] || !star[2]) return false;
    uint8_t x = 0;
    for (const char* p = line + 1; p < star; ++p) x ^= (uint8_t)*p;
    char hex[3] = {star[1], star[2], 0};
    char* end = nullptr;
    long v = strtol(hex, &end, 16);
    return end == hex + 2 && (uint8_t)v == x;
}

// Fix quality and satellite count from a GGA sentence.
inline bool parseGga(const char* line, int* fix, int* sats) {
    if (strlen(line) < 6 || strncmp(line + 3, "GGA", 3) != 0) return false;
    int field = 0;
    *fix = *sats = 0;
    for (const char* p = line; *p && *p != '*'; ++p) {
        if (*p != ',') continue;
        ++field;
        if (field == 6) *fix = atoi(p + 1);
        if (field == 7) {
            *sats = atoi(p + 1);
            return true;
        }
    }
    return false;
}

// BQ25895 ADC registers.
inline int bqBatteryMv(uint8_t reg0e) { return 2304 + 20 * (reg0e & 0x7F); }
inline int bqSystemMv(uint8_t reg0f) { return 2304 + 20 * (reg0f & 0x7F); }
inline int bqBusMv(uint8_t reg11) { return 2600 + 100 * (reg11 & 0x7F); }
inline int bqChargeMa(uint8_t reg12) { return 50 * (reg12 & 0x7F); }

// The cells have no protection board, so the firmware disconnects them itself:
// ten low readings in a row while running from the battery. Readings under
// 2.5 V mean no battery is fitted.
class LowBatteryGuard {
public:
    static constexpr int kCutoffMv = 3300;
    bool sample(bool onBattery, int mv) {
        if (!onBattery || mv >= kCutoffMv || mv < 2500) {
            count_ = 0;
            return false;
        }
        return ++count_ >= 10;
    }

private:
    int count_ = 0;
};

}  // namespace logic
