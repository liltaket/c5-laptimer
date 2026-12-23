#include "meter.h"

#include <math.h>
#include <stdlib.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"   // power() runs from IRAM: no flash-cache stalls
#include "esp_heap_caps.h"
#else
#define IRAM_ATTR
#endif

namespace mp {

BandMeter::~BandMeter() { free(blkSum_); }

namespace {

// Window x mixer in Q14. The window is a Hann window offset by half a
// sample, so none of the samples gets a zero weight: w(k) = 0.5 - 0.5 cos(2
// pi (k + 0.5) / 8). The mixer takes the pilot's baseband frequency to 0 Hz:
// sample k is turned by k eighths of a circle, so that its coefficient is
// one number with these signs, for an even k along one axis (re, im):
//   0: (+, 0)  1: (+, +)  2: (0, +)  3: (-, +)
//   4: (-, 0)  5: (-, -)  6: (0, -)  7: (+, -)
// An odd one is w(k) cos(pi / 4).
constexpr int32_t kC0 = 624, kC1 = 3576, kC2 = 11327, kC3 = 11144, kC4 = 15760, kC5 = 8009, kC6 = 5057, kC7 = 441;
static_assert(kSpectrumSign < 0, "the other way round the mixer turns the other way");
// Their sums over a block (re, im): what a mean of one adds to it.
constexpr int32_t kSumRe = kC0 + kC1 - kC3 - kC4 - kC5 + kC7, kSumIm = kC1 + kC2 + kC3 - kC5 - kC6 - kC7;
// The window's sum, 4, as floats add it up: another last bit would change
// every reading's.
constexpr float kWindowSum = 3.9999998f;
// Blocks are shifted right by so much before squaring (headroom), so the
// power is in units of (2^14 / 2^4)^2 per LSB^2 per unit window sum.
constexpr int kHeadroom = 4;

}  // namespace

bool BandMeter::configure(int n) {
    if (n < kMinSamples || n > kMaxSamples || n % kBlock) return false;
    const int blocks = n / kBlock;
    const size_t size = sizeof(int32_t) * 2 * blocks;
#ifdef ESP_PLATFORM
    int32_t* blkSum = (int32_t*)(lpRam_ ? heap_caps_malloc_prefer(size, 2, MALLOC_CAP_RTCRAM, MALLOC_CAP_8BIT) : malloc(size));
#else
    int32_t* blkSum = (int32_t*)malloc(size);
#endif
    if (!blkSum) return false;
    free(blkSum_);
    blkSum_ = blkSum;
    n_ = n;
    constexpr float unit = (16384 >> kHeadroom) * kWindowSum;
    scale_ = 1.0f / (unit * unit * blocks);
    return true;
}

void BandMeter::measure(const volatile uint32_t* words, int expectGain, MeterResult& out) const {
    int32_t sumI = 0, sumQ = 0;
    int clips = 0, gainBad = 0;
    for (int i = 0; i < n_; ++i) {
        const uint32_t w = words[i];
        const int vi = wordI(w), vq = wordQ(w);
        sumI += vi;
        sumQ += vq;
        clips += ((unsigned)(vi + 511) > 1021u) | ((unsigned)(vq + 511) > 1021u);
        gainBad += expectGain >= 0 && wordGain(w) != expectGain;
    }
    out.db = power((const uint32_t*)words);   // nothing writes a dump once it is complete
    out.dcI = sumI / (float)n_;
    out.dcQ = sumQ / (float)n_;
    out.clips = clips;
    out.gainMismatch = gainBad;
}

// One pass over the samples: the windowed, mixed block sums don't depend on
// the DC, so they are kept per block and the DC response is subtracted
// afterwards, once the mean is known.
__attribute__((optimize("O3"))) IRAM_ATTR float BandMeter::power(const uint32_t* words) const {
    const int blocks = n_ / kBlock;
    int32_t sumI = 0, sumQ = 0;
    int32_t* bs = blkSum_;
    for (const uint32_t *p = words, *end = words + n_; p != end; p += kBlock, bs += 2) {
        int32_t re, im, i, q;
        auto next = [&](int k) {
            i = wordI(p[k]), q = wordQ(p[k]);
            sumI += i, sumQ += q;
        };
        next(0), re = i * kC0, im = q * kC0;
        next(1), re += (i - q) * kC1, im += (i + q) * kC1;
        next(2), re -= q * kC2, im += i * kC2;
        next(3), re -= (i + q) * kC3, im += (i - q) * kC3;
        next(4), re -= i * kC4, im -= q * kC4;
        next(5), re -= (i - q) * kC5, im -= (i + q) * kC5;
        next(6), re += q * kC6, im -= i * kC6;
        next(7), re += (i + q) * kC7, im -= (i - q) * kC7;
        bs[0] = re, bs[1] = im;
    }
    // Mean in Q8; the DC error left over is under 1/256 LSB. n_ is at most
    // kMaxSamples, so the sums have room for it.
    const int32_t mI = sumI * 256 / n_, mQ = sumQ * 256 / n_;
    const int32_t dre = (int32_t)(((int64_t)mI * kSumRe - (int64_t)mQ * kSumIm) >> 8);
    const int32_t dim = (int32_t)(((int64_t)mI * kSumIm + (int64_t)mQ * kSumRe) >> 8);
    int64_t pw = 0;
    for (const int32_t *b = blkSum_, *end = blkSum_ + 2 * blocks; b != end; b += 2) {
        const int32_t re = (b[0] - dre) >> kHeadroom, im = (b[1] - dim) >> kHeadroom;
        pw += (int64_t)re * re + (int64_t)im * im;
    }
    const float v = (float)pw * scale_;
    return v > 1e-6f ? 10.0f * log10f(v) : -60.0f;
}

float PilotFilter::push(float rawDb, float alpha) {
    hist_[count_ % 3] = rawDb;
    ++count_;
    float med;
    if (count_ < 3) {
        med = rawDb;
    } else {
        float a = hist_[0], b = hist_[1], c = hist_[2];
        med = fmaxf(fminf(a, b), fminf(fmaxf(a, b), c));
    }
    if (count_ == 1) ema_ = med;
    else ema_ += alpha * (med - ema_);
    if (count_ >= 300) count_ = 3 + count_ % 3;  // keep the ring index, avoid overflow
    return ema_;
}

}  // namespace mp
