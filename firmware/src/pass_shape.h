// The top of a pass as a few points, for its time (detect.h, auto_finder.h):
// the centroid of the shape, not the moment of its single highest reading.
// No ESP-IDF in here.
#pragma once

#include <stdint.h>

namespace detect {

// How far from its highest reading a pass counts for its time.
constexpr uint64_t kTopUs = 750000;
// And how far under it, wire units: deep enough for the two lobes of a low
// pass, and no deeper, for the fading farther away only adds noise.
constexpr float kTopDeep = 4 * 64;
// A pass's points, decimated two to one when full.
constexpr unsigned kPoints = 32;

class Shape {
public:
    void begin(uint64_t tUs);
    void push(uint16_t level, uint64_t tUs);
    float top() const { return top_; }
    uint64_t topUs() const { return topUs_; }
    // When it happened: the centroid of what is above kTopDeep under the top.
    uint64_t time();

private:
    float top_ = 0;
    uint64_t topUs_ = 0;
    uint64_t startUs_ = 0;   // the points' times count from here
    unsigned count_ = 0, stride_ = 1, pending_ = 0;
    uint32_t pointUs_[kPoints];
    uint16_t pointLevel_[kPoints];
    uint8_t pointN_[kPoints];     // its readings
    uint64_t pendingUs_ = 0;      // sums over the readings of the point under way
    uint32_t pendingLevel_ = 0;

    void restart(uint64_t tUs);
    void flush();
};

}  // namespace detect
