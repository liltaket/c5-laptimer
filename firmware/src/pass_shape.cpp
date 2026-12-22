#include "pass_shape.h"

#include <math.h>
#include <string.h>

namespace detect {
namespace {
constexpr float kTopLevel = 3 * 64;   // 3 dB: a pass's top, whatever was outside of it
}

void Shape::restart(uint64_t tUs) {
    count_ = pending_ = 0;
    pendingUs_ = pendingLevel_ = 0;
    stride_ = 1;
    startUs_ = tUs;
}

void Shape::begin(uint64_t tUs) {
    top_ = outside_ = 0;
    topUs_ = tUs;
    restart(tUs);
}

// Keeps the readings within kTopUs of the highest; outside_ is the highest
// level of those left out.
void Shape::push(uint16_t level, uint64_t tUs) {
    if (level > top_) {
        if (tUs - topUs_ > kTopUs) {
            // Everything until now was the wait before the pass.
            outside_ = top_;
            restart(tUs);
        }
        top_ = level;
        topUs_ = tUs;
        unsigned old = 0;
        while (old < count_ && startUs_ + pointUs_[old] + kTopUs < tUs) {
            if (pointLevel_[old] > outside_) outside_ = pointLevel_[old];
            ++old;
        }
        if (old) {
            count_ -= old;
            memmove(pointUs_, pointUs_ + old, count_ * sizeof pointUs_[0]);
            memmove(pointLevel_, pointLevel_ + old, count_ * sizeof pointLevel_[0]);
        }
    } else if (tUs - topUs_ > kTopUs) {
        if (level > outside_) outside_ = level;
        return;
    }
    const uint64_t at = tUs - startUs_;
    pendingUs_ += at > 0xFFFFFFFFull ? 0xFFFFFFFFull : at;
    pendingLevel_ += level;
    if (++pending_ >= stride_) flush();
}

// A point is the mean time and level of its readings: noise averages out of
// the pass's shape instead of picking each point's time.
void Shape::flush() {
    if (!pending_) return;
    const uint32_t us = (uint32_t)(pendingUs_ / pending_);
    const uint16_t level = (uint16_t)((pendingLevel_ + pending_ / 2) / pending_);
    pending_ = 0;
    pendingUs_ = pendingLevel_ = 0;
    if (count_ == kPoints) {
        // Full: each pair becomes one point, and from now on a point takes
        // twice as many readings.
        for (unsigned i = 0; i < kPoints / 2; ++i) {
            const unsigned a = 2 * i, b = a + 1;
            pointLevel_[i] = (uint16_t)((pointLevel_[a] + pointLevel_[b] + 1) / 2);
            pointUs_[i] = (uint32_t)(((uint64_t)pointUs_[a] + pointUs_[b]) / 2);
        }
        count_ = kPoints / 2;
        stride_ *= 2;
    }
    pointLevel_[count_] = level;
    pointUs_[count_] = us;
    ++count_;
}

// The whole shape counts, so the two lobes of a low pass weigh alike
// whichever reads higher. What was left out (push) cuts the shape off at its
// level on both sides, or that side would pull the time towards it. After a
// wait before the pass only the top counts: the way from there to the gate is
// slow, the way on is not. A pass barely over `floor` can have every averaged
// point under it: then its highest point.
uint64_t Shape::time(float floor, uint64_t endUs) {
    flush();   // the last readings, short of a whole point
    if (!count_) return topUs_;
    const float topOnly = top_ - kTopLevel;
    const bool waited = outside_ > 0 && endUs - topUs_ < kTopUs;
    const float cut = waited || outside_ > topOnly ? topOnly : outside_;
    const float base = cut > floor ? cut : floor;
    double w = 0, wt = 0;
    unsigned highest = 0;
    for (unsigned i = 0; i < count_; ++i) {
        if (pointLevel_[i] > pointLevel_[highest]) highest = i;
        const float above = (float)pointLevel_[i] - base;
        if (above <= 0) continue;
        w += above;
        wt += above * (double)pointUs_[i];
    }
    return startUs_ + (w > 0 ? (uint64_t)llround(wt / w) : pointUs_[highest]);
}

}  // namespace detect
