#include "pass_shape.h"

#include <string.h>

namespace detect {

void Shape::restart(uint64_t tUs) {
    count_ = pending_ = 0;
    pendingUs_ = pendingLevel_ = 0;
    stride_ = 1;
    startUs_ = tUs;
}

void Shape::begin(uint64_t tUs) {
    top_ = 0;
    topUs_ = tUs;
    restart(tUs);
}

// Keeps the readings within kTopUs and kTopDeep of the highest.
void Shape::push(uint16_t level, uint64_t tUs) {
    if (level > top_) {
        if (tUs - topUs_ > kTopUs) restart(tUs);   // all until now was a wait before the pass
        top_ = level;
        topUs_ = tUs;
        unsigned old = 0;
        while (old < count_ && (startUs_ + pointUs_[old] + kTopUs < tUs || pointLevel_[old] < top_ - kTopDeep)) ++old;
        if (old) {
            count_ -= old;
            memmove(pointUs_, pointUs_ + old, count_ * sizeof pointUs_[0]);
            memmove(pointLevel_, pointLevel_ + old, count_ * sizeof pointLevel_[0]);
            memmove(pointN_, pointN_ + old, count_);
            if (count_ <= kPoints / 4 && stride_ > 1) {   // room again: finer points from here on
                flush();
                stride_ = 1;
            }
        }
    } else if (tUs - topUs_ > kTopUs || level < top_ - kTopDeep) {
        return flush();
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
    const uint8_t readings = (uint8_t)(pending_ > 255 ? 255 : pending_);
    pending_ = 0;
    pendingUs_ = pendingLevel_ = 0;
    if (count_ == kPoints) {
        // Full: each pair becomes one point, and from now on a point takes
        // twice as many readings.
        for (unsigned i = 0; i < kPoints / 2; ++i) {
            const unsigned a = 2 * i, b = a + 1;
            const uint32_t na = pointN_[a], nb = pointN_[b], n = na + nb;
            pointLevel_[i] = (uint16_t)((pointLevel_[a] * na + pointLevel_[b] * nb + n / 2) / n);
            pointUs_[i] = (uint32_t)(((uint64_t)pointUs_[a] * na + (uint64_t)pointUs_[b] * nb) / n);
            pointN_[i] = (uint8_t)(n > 255 ? 255 : n);
        }
        count_ = kPoints / 2;
        stride_ *= 2;
    }
    pointLevel_[count_] = level;
    pointUs_[count_] = us;
    pointN_[count_] = readings;
    ++count_;
}

// Each point weighs its height over the bottom, so the two lobes of a low pass
// weigh alike whichever reads higher. Every averaged point can be under a very
// short top: then its highest point.
uint64_t Shape::time() {
    flush();   // the last readings, short of a whole point
    if (!count_) return topUs_;
    uint64_t w = 0, wt = 0;
    unsigned highest = 0;
    for (unsigned i = 0; i < count_; ++i) {
        if (pointLevel_[i] > pointLevel_[highest]) highest = i;
        const int above = pointLevel_[i] - (top_ - kTopDeep);
        if (above <= 0) continue;
        const uint32_t weight = (uint32_t)above * pointN_[i];
        w += weight;
        wt += (uint64_t)weight * pointUs_[i];
    }
    return startUs_ + (w ? (wt + w / 2) / w : pointUs_[highest]);
}

}  // namespace detect
