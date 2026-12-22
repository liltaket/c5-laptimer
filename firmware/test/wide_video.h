// Digital video as the meter reads it, for the PC tests: HDZero is noise-like
// and flat, 27 MHz wide or 17 MHz in its narrow mode (hdz_bw in the source of
// HDZero's goggles). Made as I/Q samples and read by the scan's own meter
// (src/meter.h). How steep its sides are, and what the receiver lets through
// 40 MHz from the LO, is assumed.
#pragma once

#include <math.h>
#include <stdint.h>

#include <algorithm>
#include <vector>

#include "meter.h"

class WideVideo {
public:
    static constexpr int kFar = 60;     // MHz: nothing is read farther away
    static constexpr int kReads = 48;   // different readings kept of each distance

    // shoulderDb: what a driven amplifier spreads over three times the width.
    // rms: of I and Q each, in LSB; the converter clips at 511.
    explicit WideVideo(double widthMhz, double shoulderDb = 200, double rms = 120) {
        constexpr int n = 256;   // the scan's dump
        constexpr double step = 80.0 / n;
        mp::BandMeter meter;
        meter.configure(n, 10000000);
        std::vector<double> co(n), si(n);
        for (int i = 0; i < n; ++i) co[i] = cos(2 * M_PI * i / n), si[i] = sin(2 * M_PI * i / n);
        for (int off = -kFar; off <= kFar; ++off)
            for (int k = 0; k < kReads; ++k) {
                std::vector<double> re(n), im(n);
                for (int bin = -n / 2; bin < n / 2; ++bin) {
                    // This part of the spectrum, over the LO, and from the video's middle.
                    const double from = fabs(mp::kSpectrumSign * bin * step - 10 - off);
                    const double amp = from <= widthMhz / 2 ? 1 : from <= widthMhz * 1.5 ? pow(10, -shoulderDb / 20) : 0;
                    if (amp < 1e-6) continue;
                    const double a = amp * gauss(), b = amp * gauss();
                    for (int i = 0; i < n; ++i) {
                        const int at = (bin * i) & (n - 1);
                        re[i] += a * co[at] - b * si[at];
                        im[i] += a * si[at] + b * co[at];
                    }
                }
                uint32_t words[n];
                const double lsb = rms / sqrt(widthMhz / step);
                for (int i = 0; i < n; ++i) words[i] = pack(re[i] * lsb) | pack(im[i] * lsb) << 10;
                power_[off + kFar][k] = pow(10, meter.power(words) / 10);
            }
        double top = 0;
        for (double p : power_[kFar]) top += p / kReads;
        for (auto& at : power_)
            for (double& p : at) p /= top;
    }
    // The power of one reading, 1 the mean on the video's own channel, of a
    // channel so far from it. part: 0..1, which of the readings.
    double read(double offMhz, double part) const {
        const long off = lround(offMhz);
        return labs(off) > kFar ? 0 : power_[off + kFar][std::min(kReads - 1, (int)(part * kReads))];
    }
    double db(int offMhz) const {
        double sum = 0;
        for (double p : power_[offMhz + kFar]) sum += p / kReads;
        return 10 * log10(sum + 1e-9);
    }

private:
    double power_[2 * kFar + 1][kReads];
    uint64_t seed_ = 88172645463325252ull;
    double uniform() {
        seed_ ^= seed_ << 13;
        seed_ ^= seed_ >> 7;
        seed_ ^= seed_ << 17;
        return (double)(seed_ >> 11) / 9007199254740992.0;
    }
    double gauss() { return sqrt(-2 * log(uniform() + 1e-12)) * cos(2 * M_PI * uniform()); }
    static uint32_t pack(double v) { return (uint32_t)std::max(-512L, std::min(511L, lround(v))) & 0x3FF; }
};
