#include "auto_finder.h"

#include <math.h>
#include <string.h>

namespace detect {
namespace {

constexpr float kDb = 64.0f;   // wire units per dB
constexpr float kRise = 10 * kDb;
constexpr float kReleaseUs = 85000;       // time constant of the level's fall
constexpr uint64_t kBelowUs = 300000;     // this long under the end: two lobes are one hump
// A drone that lands beside the gate ends the hump too: this much down from
// the top for so long, and so long after it.
constexpr float kEased = 3 * kDb;
constexpr uint64_t kEasedUs = 1000000, kEasedTopUs = 2000000;
constexpr uint64_t kLevelUs = 5000000;    // never down: a VTX turned on, not a hump
constexpr float kAlike = 6 * kDb;
constexpr uint64_t kApartUs = 2000000;    // passes at least this far apart, while learning
constexpr float kUnder = 8 * kDb;
constexpr float kUnderEarly = 4 * kDb;
constexpr float kEarlyLap = 0.75f;
constexpr float kFollow = 1.5f * kDb;     // the usual top moves at most this much a pass
constexpr float kOver = 8 * kDb;          // two passes this much over it: it was wrong
constexpr float kTimeOver = 10 * kDb;     // a pass is timed over this much under its top
constexpr float kLeak = 30 * kDb;         // another seat this much stronger is what is heard
constexpr float kLostLaps = 2.5f;
constexpr float kLostUs = 20000000;

float middle(float a, float b, float c) { return fmaxf(fminf(a, b), fminf(fmaxf(a, b), c)); }

}  // namespace

float AutoFinder::lowestTop() const { return usual_ - kUnder; }

void AutoFinder::stop() { sampled_ = high_ = false; }

bool AutoFinder::lost(uint64_t nowUs) const {
    return learned_ && !releasing_ && !ready_ && count_ >= 2 &&
           (float)(nowUs - passUs_) > fmaxf(kLostLaps * lapUs_, kLostUs);
}

void AutoFinder::sample(uint16_t wire, uint64_t tUs, float other, Shape* shape) {
    if (!sampled_) {
        sampled_ = true;
        last_[0] = last_[1] = wire;
        level_ = low_ = wire;
        lastUs_ = tUs;
    }
    // The middle of three: a burst in one reading is nothing.
    const float x = middle(last_[0], last_[1], wire);
    last_[0] = last_[1];
    last_[1] = wire;
    const float dt = (float)(tUs - lastUs_);
    lastUs_ = tUs;
    if (x > level_) level_ = x;
    else level_ += (x - level_) * fminf(1, dt / kReleaseUs);

    if (!high_) {
        if (level_ < low_) low_ = level_;
        if (level_ <= low_ + kRise) return;
        high_ = true;
        top_ = 0;
        topUs_ = tUs;
        if (shape) shape->begin(tUs);
    }
    if (shape) shape->push((uint16_t)x, tUs);
    if (x > top_) {
        top_ = x;
        topUs_ = tUs;
        other_ = other;
        belowUs_ = easedUs_ = 0;
    }
    if (level_ >= top_ - kRise) belowUs_ = 0;
    else if (!belowUs_) belowUs_ = tUs;
    if (level_ >= top_ - kEased) easedUs_ = 0;
    else if (!easedUs_) easedUs_ = tUs;
    const bool ended = belowUs_ && tUs - belowUs_ >= kBelowUs;
    const bool landed = easedUs_ && tUs - easedUs_ >= kEasedUs && tUs - topUs_ >= kEasedTopUs;
    const bool steady = tUs - topUs_ >= kLevelUs;
    if (!ended && !landed && !steady) return;
    high_ = false;
    low_ = level_;
    if (!ended && !landed) return;
    if (other > top_ + kLeak || other_ > top_ + kLeak) return;
    hump({shape ? shape->time(top_ - kTimeOver, ended ? belowUs_ : tUs) : topUs_, top_});
}

void AutoFinder::counted(uint64_t us) {
    if (passUs_) {
        const float lap = (float)(us - passUs_);
        // A much longer one missed a pass, or was a break.
        if (lapUs_ == 0) lapUs_ = lap;
        else if (lap < 1.5f * lapUs_) lapUs_ += (lap - lapUs_) / 4;
    }
    passUs_ = us;
}

void AutoFinder::keep(const Hump& h) {
    if (count_ == kHeld) memmove(humps_, humps_ + 1, --count_ * sizeof humps_[0]);
    humps_[count_++] = h;
}

void AutoFinder::hump(const Hump& h) {
    if (learned_) {
        const bool early = lapUs_ > 0 && (float)(h.us - passUs_) < kEarlyLap * lapUs_;
        if (h.top >= usual_ - (early ? kUnderEarly : kUnder)) {
            if (h.top <= usual_ + kOver) {
                usual_ += fmaxf(-kFollow, fminf(kFollow, (h.top - usual_) / 4));
                strong_ = 0;
            } else if (strong_ > 0) {
                usual_ = fminf(h.top, strong_);
                strong_ = 0;
            } else {
                strong_ = h.top;
            }
            counted(h.us);
            count_ = 0;
            keep(h);
            ready_ = true;
            return;
        }
        keep(h);
        if (!lost(h.us)) return;
    } else {
        keep(h);
    }
    learn();
}

// Two or more humps as strong as the strongest are the passes.
void AutoFinder::learn() {
    float best = 0;
    for (unsigned i = 0; i < count_; ++i) best = fmaxf(best, humps_[i].top);
    Hump passes[kHeld];
    uint8_t n = 0;
    float sum = 0;
    for (unsigned i = 0; i < count_; ++i) {
        const Hump& h = humps_[i];
        if (h.top < best - kAlike || (n && h.us - passes[n - 1].us < kApartUs)) continue;
        passes[n++] = h;
        sum += h.top;
    }
    if (n < 2) return;
    learned_ = true;
    usual_ = sum / n;
    strong_ = 0;
    memcpy(humps_, passes, n * sizeof humps_[0]);
    count_ = releasing_ = n;
    passUs_ = 0;
    lapUs_ = 0;
    for (unsigned i = 0; i < n; ++i) counted(passes[i].us);
}

bool AutoFinder::next(Pass* out) {
    if (!releasing_ && !ready_) return false;
    *out = {humps_[0].us, humps_[0].top, releasing_ != 0};
    if (releasing_) --releasing_;
    ready_ = false;
    memmove(humps_, humps_ + 1, --count_ * sizeof humps_[0]);
    return true;
}

}  // namespace detect
