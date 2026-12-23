#include "auto_finder.h"

#include <math.h>
#include <string.h>

namespace detect {
namespace {

constexpr float kDb = 64.0f;   // wire units per dB
constexpr float kRise = 10 * kDb;
constexpr float kReleaseUs = 85000;       // time constant of the level's fall
constexpr uint64_t kShortestUs = 50000;   // shorter is no drone, by the level
// The level falls so slowly that a weak burst looks long: the readings must be
// within kNearTop of the top for kNearUs too, all told. A weak drone that goes
// by 30 cm away at 160 km/h takes just longer.
constexpr float kNearTop = 6 * kDb;
constexpr uint32_t kNearUs = 15000;
// Wi-Fi beside the timer falls to the noise between its packets. A drone stays
// near the top for kShare of the time from the first reading there to the
// last, or for kStayUs without a break.
constexpr float kShare = 0.7f;
constexpr uint32_t kStayUs = 60000;
constexpr uint64_t kBelowUs = 300000;     // this long under the end: two lobes are one hump
// A drone that lands beside the gate ends the hump too: this much down from
// the top for so long, and so long after it.
constexpr float kEased = 3 * kDb;
constexpr uint64_t kEasedUs = 1000000, kEasedTopUs = 2000000;
constexpr uint64_t kLevelUs = 5000000;    // never down: a VTX turned on, not a hump
// Quick: this much lower kAwayUs and more from the top, before it and after.
// A receiver that is saturated makes the top flat: it may last so long.
constexpr float kQuick = 4 * kDb, kFlat = 1 * kDb;
constexpr uint64_t kFlatUs = 1500000;
constexpr uint64_t kPastUs = 170000, kAwayUs = 1000000;   // kPast of them
constexpr float kSure = 2 * kDb;          // at most this much under the known top: a pass, quick or not
constexpr float kAlike = 6 * kDb;
constexpr uint64_t kApartUs = 2000000;    // passes at least this far apart, while learning
constexpr float kEarlyLap = 0.75f;
constexpr float kFollow = 1.5f * kDb;     // the usual top moves at most this much a pass
constexpr float kOver = 8 * kDb;          // two passes this much over it: it was wrong
constexpr float kLeak = 30 * kDb;         // another seat this much stronger is what is heard
constexpr float kLostLaps = 2.5f;
constexpr float kLostUs = 20000000;
constexpr uint64_t kLongestLapUs = 90000000;   // longer was a break
constexpr float kWeak = 14 * kDb;         // a pass handed over late is at most this much under the usual top
constexpr float kDueFrom = 0.6f, kDueTo = 1.4f;   // laps after the last pass
constexpr float kEven = 1.5f;             // laps that differ less are alike
constexpr float kNear = 10 * kDb;         // passes under a given top by more are learned more slowly

// Whether they came about a lap apart.
bool even(const AutoFinder::Hump* h, unsigned n) {
    for (unsigned i = 2; i < n; ++i) {
        const float a = (float)(h[i - 1].us - h[i - 2].us), b = (float)(h[i].us - h[i - 1].us);
        if (a >= kEven * b || b >= kEven * a) return false;
    }
    return true;
}

float middle(float a, float b, float c) { return fmaxf(fminf(a, b), fminf(fmaxf(a, b), c)); }

}  // namespace

void AutoFinder::stop() { sampled_ = high_ = false; }

void AutoFinder::settle(float top) {
    learned_ = true;
    usual_ = top;
    strong_ = 0;
    count_ = releasing_ = 0;
    ready_ = false;
    passUs_ = 0;
    lapUs_ = 0;
}

bool AutoFinder::lost(uint64_t nowUs) const {
    return learned_ && !releasing_ && !ready_ && count_ >= 2 && nowUs - humps_[count_ - 1].us < kLongestLapUs &&
           (float)(nowUs - passUs_) > fmaxf(kLostLaps * lapUs_, kLostUs);
}

// A weaker hump that came when a pass could be due.
bool AutoFinder::due(const Hump& h) const {
    return h.top >= usual_ - kWeak && (float)(h.us - passUs_) >= kDueFrom * lapUs_;
}

unsigned AutoFinder::held(uint64_t sinceUs, uint64_t nowUs) const {
    const bool all = releasing_ || ready_ || !learned_ || lost(nowUs);
    unsigned n = 0;
    for (unsigned i = 0; i < count_; ++i) {
        const Hump& h = humps_[i];
        n += h.us >= sinceUs && (releasing_ || ready_ || nowUs - h.us < kLongestLapUs) && (all || due(h));
    }
    return n;
}

const AutoFinder::Hump* AutoFinder::sample(uint16_t wire, uint64_t tUs, float other, Shape* shape) {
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
        if (level_ <= low_ + kRise) return nullptr;
        high_ = true;
        top_ = older_ = before_ = after_ = 0;
        topUs_ = pastUs_ = roseUs_ = tUs;
        nearUs_ = longestUs_ = stayUs_ = gapsUs_ = awayUs_ = 0;
        memset(past_, 0, sizeof past_);
        if (shape) shape->begin(tUs);
    }
    if (shape) shape->push((uint16_t)x, tUs);
    if (tUs - pastUs_ >= kPastUs) {
        pastUs_ = tUs;
        pastAt_ = (uint8_t)((pastAt_ + 1) % kPast);
        older_ = fmaxf(older_, past_[pastAt_]);
        past_[pastAt_] = 0;
    }
    if (x > past_[pastAt_]) past_[pastAt_] = (uint16_t)x;
    // Far over the top so far: what came before was not near this one.
    if (x > top_ + kNearTop) nearUs_ = longestUs_ = stayUs_ = gapsUs_ = awayUs_ = 0;
    if (x > top_) {
        top_ = x;
        topUs_ = flatUs_ = tUs;
        other_ = other;
        before_ = older_;
        after_ = 0;
        belowUs_ = easedUs_ = 0;
    } else if (x >= top_ - kFlat) {
        flatUs_ = tUs;
        after_ = 0;
    } else if (tUs - flatUs_ >= kAwayUs) {
        after_ = fmaxf(after_, x);
    }
    if (x >= top_ - kNearTop) {
        nearUs_ += (uint32_t)dt;
        stayUs_ += (uint32_t)dt;
        if (stayUs_ > longestUs_) longestUs_ = stayUs_;
        gapsUs_ += awayUs_;
        awayUs_ = 0;
    } else {
        awayUs_ += (uint32_t)dt;
        stayUs_ = 0;
    }
    if (level_ >= top_ - kRise) belowUs_ = 0;
    else if (!belowUs_) belowUs_ = tUs;
    if (level_ >= top_ - kEased) easedUs_ = 0;
    else if (!easedUs_) easedUs_ = tUs;
    const bool ended = belowUs_ && tUs - belowUs_ >= kBelowUs;
    const bool landed = easedUs_ && tUs - easedUs_ >= kEasedUs && tUs - topUs_ >= kEasedTopUs;
    const bool steady = tUs - topUs_ >= kLevelUs;
    if (!ended && !landed && !steady) return nullptr;
    high_ = false;
    low_ = level_;
    if ((!ended && !landed) || nearUs_ < kNearUs || (ended && belowUs_ - roseUs_ < kShortestUs)) return nullptr;
    if (longestUs_ < kStayUs && (float)nearUs_ < kShare * (float)(nearUs_ + gapsUs_)) return nullptr;
    if (other > top_ + kLeak || other_ > top_ + kLeak) return nullptr;
    ended_ = {shape ? shape->time() : topUs_, top_,
              top_ - fmaxf(before_, after_) >= kQuick && flatUs_ - topUs_ <= kFlatUs};
    hump(ended_);
    return &ended_;
}

void AutoFinder::counted(uint64_t us) {
    // A much longer lap missed a pass, or was a break.
    if (passUs_ && us - passUs_ < kLongestLapUs) {
        const float lap = (float)(us - passUs_);
        if (lapUs_ == 0) lapUs_ = lap;
        else if (lap < kEven * lapUs_) lapUs_ += (lap - lapUs_) / 4;
    }
    passUs_ = us;
}

void AutoFinder::keep(const Hump& h) {
    // From before a break: another VTX power may hold now. A first pass as
    // strong as this one was one, though.
    if (count_ && h.us - humps_[count_ - 1].us > kLongestLapUs &&
        (learned_ || fabsf(h.top - humps_[count_ - 1].top) > kAlike))
        count_ = 0;
    if (count_ == kHeld) {
        // The oldest goes; but first the weakest, if it cannot be a pass like
        // the strongest: a rise in every lap must not push the passes out.
        unsigned weak = 0, strong = 0;
        for (unsigned i = 1; i < count_; ++i) {
            if (humps_[i].top < humps_[weak].top) weak = i;
            if (humps_[i].top > humps_[strong].top) strong = i;
        }
        if (humps_[weak].top >= humps_[strong].top - kAlike) weak = 0;
        --count_;
        memmove(humps_ + weak, humps_ + weak + 1, (count_ - weak) * sizeof humps_[0]);
    }
    humps_[count_++] = h;
}

void AutoFinder::hump(const Hump& h) {
    if (!learned_) {
        if (!h.quick) return;
        keep(h);
        learn(false);
        return;
    }
    // Before a lap is known, also after a fly-through: only what flew past, or
    // came as close as the passes do.
    if (lapUs_ == 0 && !h.quick && h.top < usual_ - kSure) return;
    const bool early = lapUs_ > 0 && (float)(h.us - passUs_) < kEarlyLap * lapUs_;
    if (h.top < usual_ - (early ? under_ / 2 : under_)) {
        if (!h.quick) return;
        keep(h);
        if (follow_ && lost(h.us)) learn(true);
        return;
    }
    // The first that is near enough to a given top that is too high: those held
    // back before it can be laps too.
    if (follow_ && lapUs_ == 0 && count_) {
        keep(h);
        if (learn(true)) return;
        --count_;
    }
    if (!follow_) {
    } else if (h.top <= usual_ + kOver) {
        usual_ += fmaxf(-kFollow, fminf(kFollow, (h.top - usual_) / 4));
        if (!strongLast_) strong_ = 0;
        strongLast_ = false;
    } else if (strong_ > 0) {
        usual_ = fminf(h.top, strong_);
        strong_ = 0;
    } else {
        strong_ = h.top;
        strongLast_ = true;
    }
    fill(h);
    counted(h.us);
    keep(h);
    if (count_ > 1) releasing_ = count_;
    else ready_ = true;
}

// h is a pass. Of those held back before it only the ones stay that came a
// lap after the last pass, and a lap before h: passes too.
void AutoFinder::fill(const Hump& h) {
    uint8_t n = 0;
    for (unsigned from = 0; lapUs_ > 0 && passUs_;) {
        unsigned best = count_;
        for (unsigned i = from; i < count_; ++i) {
            const Hump& w = humps_[i];
            if (due(w) && (float)(w.us - passUs_) <= kDueTo * lapUs_ && (float)(h.us - w.us) >= kDueFrom * lapUs_ &&
                (best == count_ || w.top > humps_[best].top))
                best = i;
        }
        if (best == count_) break;
        humps_[n] = humps_[best];
        counted(humps_[n++].us);
        from = best + 1;
    }
    count_ = n;
}

// Two or more humps as strong as the strongest are the passes. It takes three
// at an even pace when another top was known, or when something stronger came
// before them: a lone pass before the VTX was set down. And four far under a
// given top.
bool AutoFinder::learn(bool again) {
    for (unsigned from = 0; count_ - from >= 2; again = true) {
        unsigned best = from;
        for (unsigned i = from; i < count_; ++i)
            if (humps_[i].top > humps_[best].top) best = i;
        Hump passes[kHeld];
        uint8_t n = 0;
        float sum = 0;
        for (unsigned i = from; i < count_; ++i) {
            const Hump& h = humps_[i];
            if (h.top < humps_[best].top - kAlike || (n && h.us - passes[n - 1].us < kApartUs)) continue;
            passes[n++] = h;
            sum += h.top;
        }
        const uint8_t need = given_ > 0 && sum / n < given_ - kNear ? 4 : again ? 3 : 2;
        if (n < need || !even(passes + n - need, need)) {
            from = best + 1;
            continue;
        }
        settle(sum / n);
        memcpy(humps_, passes, n * sizeof humps_[0]);
        count_ = releasing_ = n;
        for (unsigned i = 0; i < n; ++i) counted(passes[i].us);
        return true;
    }
    return false;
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
