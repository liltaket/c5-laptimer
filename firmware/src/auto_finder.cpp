#include "auto_finder.h"

#include <math.h>
#include <string.h>

#include <algorithm>

namespace detect {
namespace {

// Readings are whole numbers, and are compared as such: the C5 has no float
// unit, and this runs for every one of them.
constexpr int kDb = 64;   // wire units per dB
constexpr int kRise = 10 * kDb;
constexpr uint32_t kReleaseUs = 85000;    // time constant of the level's fall
constexpr uint32_t kShortestUs = 50000;   // shorter is no drone, by the level
// The level falls so slowly that a weak burst looks long: the readings must be
// within kNearTop of the top for kNearUs too, all told. A weak drone that goes
// by 30 cm away at 160 km/h takes just longer.
constexpr int kNearTop = 6 * kDb;
constexpr uint32_t kNearUs = 15000;
// Wi-Fi beside the timer falls to the noise between its packets. A drone stays
// near the top for kShare % of the time from the first reading there to the
// last, or for kStayUs without a break.
constexpr uint32_t kShare = 70, kStayUs = 60000;
// After a longer hole in the readings nobody knows what was there: it counts
// as this much.
constexpr uint32_t kHoleUs = 5000;
constexpr uint32_t kBelowUs = 300000;     // this long under the end: two lobes are one hump
// A drone that lands beside the gate ends the hump too: this much down from
// the top for so long, and so long after it.
constexpr int kEased = 3 * kDb;
constexpr uint32_t kEasedUs = 1000000, kEasedTopUs = 2000000;
constexpr uint32_t kLevelUs = 5000000;    // never down: a VTX turned on, not a hump
static_assert(AutoFinder::kGapUs > kLevelUs);
// A hump that goes on for longer rose this long ago: far before all else that is
// timed in it, and 32 bits do not turn over.
constexpr uint32_t kLongAgoUs = 1u << 31;
static_assert(kLongAgoUs / 100 > AutoFinder::kGapUs + kLevelUs);
// From a stand a hump starts with this rise, and is one when it falls by
// kStoodFall this soon after the top, the readings slower than kOffUs. More than
// kStoodUp over the stand it came from farther away.
constexpr int kStoodRise = 3 * kDb, kStoodFall = 14 * kDb, kStoodUp = 12 * kDb;
constexpr uint32_t kStoodUs = 2500000, kOffUs = 60000;
// Quick: this much lower kAwayUs and more from the top, before it and after.
// A receiver that is saturated makes the top flat: it may last so long.
constexpr int kQuick = 4 * kDb, kFlat = 1 * kDb;
constexpr uint32_t kFlatUs = 1500000;
constexpr uint32_t kPastUs = 170000, kAwayUs = 1000000;   // kPast of them
constexpr float kSure = 2 * kDb;          // at most this much under the known top: a pass, quick or not
constexpr float kAlike = 6 * kDb;
constexpr uint64_t kApartUs = 2000000;    // passes are at least this far apart
constexpr float kEarlyLap = 0.75f;
constexpr float kFollow = 1.5f * kDb;     // the usual top moves at most this much a pass
constexpr float kOver = 8 * kDb;          // two passes this much over it: it was wrong
constexpr int kLeak = 30 * kDb;           // another seat this much stronger is what is heard
constexpr int kEcho = 20 * kDb, kAlong = 4 * kDb;   // or this much, if it rose and fell along with it
constexpr float kLostLaps = 2.5f;
constexpr float kLostUs = 20000000;
constexpr uint64_t kLongestLapUs = 90000000;   // longer was a break
constexpr float kWeak = 14 * kDb;         // a pass handed over late is at most this much under the usual top
constexpr float kDueFrom = 0.6f, kDueTo = 1.4f;   // laps after the last pass
static_assert(kLongestLapUs / AutoFinder::kDueStepUs <= UINT16_MAX);
constexpr float kEven = 1.5f;             // laps that differ less are alike
constexpr float kNear = 10 * kDb;         // passes under a given top by more are learned more slowly
constexpr float kDown = 12 * kDb;         // passes under the known top by less need no even pace

bool even(float a, float b) { return a < kEven * b && b < kEven * a; }

// Whether they came about a lap apart.
bool even(const AutoFinder::Hump* h, unsigned n) {
    for (unsigned i = 2; i < n; ++i) {
        if (!even((float)(h[i - 1].us - h[i - 2].us), (float)(h[i].us - h[i - 1].us))) return false;
    }
    return true;
}

uint16_t middle(uint16_t a, uint16_t b, uint16_t c) { return std::max(std::min(a, b), std::min(std::max(a, b), c)); }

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
    due_ = long_ = 0;
}

bool AutoFinder::lost(uint64_t nowUs) const {
    return learned_ && !releasing_ && !ready_ && count_ >= 2 && nowUs - humps_[count_ - 1].us < kLongestLapUs &&
           (float)(nowUs - passUs_) > fmaxf(kLostLaps * lapUs_, kLostUs);
}

// A weaker hump that came when a pass could be due.
bool AutoFinder::due(const Hump& h) const {
    return h.top >= usual_ - kWeak && (float)(h.us - passUs_) >= kDueFrom * dueUs();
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

float AutoFinder::heldTop(uint64_t nowUs) const {
    for (unsigned i = count_; i--;)
        if (held(humps_[i].us, nowUs)) return humps_[i].top;
    return NAN;
}

void AutoFinder::begin(uint16_t x, uint16_t other, uint64_t tUs, Shape& shape) {
    high_ = true;
    from_ = x;
    otherFrom_ = other;
    top_ = older_ = before_ = after_ = 0;
    topUs_ = pastUs_ = roseUs_ = nowUs_;
    nearUs_ = longestUs_ = stayUs_ = gapsUs_ = awayUs_ = 0;
    memset(past_, 0, sizeof past_);
    shape.begin(tUs);
}

bool AutoFinder::sample(uint16_t wire, uint64_t tUs, uint32_t sinceUs, uint16_t other, Shape& shape, Hump* ended) {
    if (!sampled_) {
        sampled_ = true;
        last_[0] = last_[1] = wire;
        level_ = low_ = stand_ = wire;
        stood_ = round_;
        sinceUs = 0;
    }
    // The middle of three: a burst in one reading is nothing.
    const uint16_t x = middle(last_[0], last_[1], wire);
    last_[0] = last_[1];
    last_[1] = wire;
    const float over = x - level_;
    if (over > 0) level_ = x;
    else level_ += sinceUs < kReleaseUs ? over * ((float)sinceUs / kReleaseUs) : over;

    if (!high_) {
        // Only a rise can take it over the lowest level by so much.
        if (over <= 0) {
            if (level_ < low_) low_ = level_;
            if (stood_ && level_ < top_ - kStoodFall) stood_ = false;
            return false;
        }
        small_ = level_ <= low_ + kRise;
        if (small_ && (!stood_ || level_ <= low_ + kStoodRise)) return false;
        begin(x, other, tUs, shape);
    } else {
        nowUs_ += sinceUs;
        if (small_) {
            if (level_ < low_) low_ = level_;
            if (level_ > low_ + kRise) {
                small_ = false;
                begin(x, other, tUs, shape);
            }
        }
    }
    const uint32_t nowUs = nowUs_;
    shape.push(x, tUs);
    if (nowUs - pastUs_ >= kPastUs) {
        pastUs_ = nowUs;
        if (nowUs - roseUs_ > kLongAgoUs) roseUs_ = nowUs - kLongAgoUs;
        pastAt_ = (uint8_t)((pastAt_ + 1) % kPast);
        older_ = std::max(older_, past_[pastAt_]);
        past_[pastAt_] = 0;
    }
    if (x > past_[pastAt_]) past_[pastAt_] = x;
    // Far over the top so far: what came before was not near this one.
    if (x > top_ + kNearTop) nearUs_ = longestUs_ = stayUs_ = gapsUs_ = awayUs_ = 0;
    if (x > stand_ + kStoodUp) stood_ = false;
    if (x > top_) {
        top_ = x;
        topUs_ = flatUs_ = nowUs;
        other_ = other;
        before_ = older_;
        after_ = 0;
        below_ = eased_ = false;
    } else if (x >= top_ - kFlat) {
        flatUs_ = nowUs;
        after_ = 0;
    } else if (nowUs - flatUs_ >= kAwayUs) {
        after_ = std::max(after_, x);
    }
    const uint32_t knownUs = sinceUs < kHoleUs ? sinceUs : kHoleUs;
    if (x >= top_ - kNearTop) {
        nearUs_ += knownUs;
        stayUs_ += knownUs;
        longestUs_ = std::max(longestUs_, stayUs_);
        gapsUs_ += awayUs_;
        awayUs_ = 0;
        highUs_ = overUs_ = nowUs;
    } else {
        awayUs_ += knownUs;
        stayUs_ = 0;
        if (x >= top_ - kStoodFall) overUs_ = nowUs;
    }
    const int level = (int)level_;   // what is under it stays under it
    if (level >= top_ - kRise) below_ = false;
    else if (!below_) below_ = true, belowUs_ = nowUs;
    if (level >= top_ - kEased) eased_ = false;
    else if (!eased_) eased_ = true, easedUs_ = nowUs;
    // No more than has to be known for each reading: with eight seats on this is a part of the scan's pace.
    const uint32_t topAgoUs = nowUs - topUs_;
    const bool gone = level < top_ - kStoodFall;
    const auto quick = [&] { return top_ - std::max(before_, after_) >= kQuick && flatUs_ - topUs_ <= kFlatUs; };
    // From a stand it is waited for a little longer: whether it flies away.
    const bool sank = small_ ? gone : below_ && nowUs - belowUs_ >= kBelowUs && (!stood_ || gone || topAgoUs > kStoodUs || quick());
    const bool landed = !small_ && eased_ && nowUs - easedUs_ >= kEasedUs && topAgoUs >= kEasedTopUs;
    if (!sank && !landed && topAgoUs < kLevelUs) return false;
    const bool flew = stood_ && gone && topAgoUs <= kStoodUs && overUs_ - highUs_ >= kOffUs;
    high_ = false;
    stood_ = round_ && !sank;
    if (stood_) stand_ = top_;
    if (small_ && !sank) return false;
    low_ = level_;
    if (small_ && !flew) return false;
    if ((!sank && !landed) || nearUs_ < kNearUs || (sank && belowUs_ - roseUs_ < kShortestUs)) return false;
    if (longestUs_ < kStayUs && nearUs_ < (uint64_t)(nearUs_ + gapsUs_) * kShare / 100) return false;
    if (other > top_ + kLeak || other_ > top_ + kLeak) return false;
    // A weak pilot's own passes come while others are near, too: as strong as
    // the usual ones they stay.
    if ((!learned_ || top_ < usual_ - kAlike) && other_ > top_ + kEcho && other_ - otherFrom_ > top_ - from_ - kAlong &&
        other_ - other > top_ - x - kAlong)
        return false;
    *ended = {shape.time(), top_, quick() || flew, !quick() && flew};
    hump(*ended);
    return true;
}

void AutoFinder::counted(uint64_t us) {
    // A much longer lap missed a pass, or was a break.
    if (passUs_ && us - passUs_ < kLongestLapUs) {
        const float lap = (float)(us - passUs_);
        if (lapUs_ == 0) lapUs_ = lap;
        else if (lap < kEven * lapUs_) lapUs_ += (lap - lapUs_) / 4;
        const uint16_t due = (uint16_t)((us - passUs_) / kDueStepUs);
        if (due_ == 0) due_ = due;
        else if (due < kEven * due_) due_ = (uint16_t)(due_ + (due - due_) / 4), long_ = 0;
        // Two alike in a row are taken for laps. Every second pass missing
        // twice in a row looks the same: a weak pass soon after is lost then.
        else if (long_ && even(due, long_)) due_ = std::min(due, long_), long_ = 0;
        else long_ = due;
    } else {
        long_ = 0;   // a break between two is not in a row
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
    // The same pass once more: it turned by the gate, or was hidden for a moment.
    if (passUs_ && h.us < passUs_ + kApartUs) return;
    // Before a lap is known, also after a fly-through: only what flew past, or
    // came as close as the passes do.
    if (lapUs_ == 0 && !h.quick && h.top < usual_ - kSure) return;
    const bool early = lapUs_ > 0 && (float)(h.us - passUs_) < kEarlyLap * lapUs_;
    if (h.top < usual_ - (early ? under_ / 2.0f : (float)under_)) {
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
    for (unsigned from = 0; due_ && passUs_;) {
        unsigned best = count_;
        for (unsigned i = from; i < count_; ++i) {
            const Hump& w = humps_[i];
            if (due(w) && (float)(w.us - passUs_) <= kDueTo * dueUs() && (float)(h.us - w.us) >= kDueFrom * dueUs() &&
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
// given top. A known top that is not far too high goes down at any pace: no
// pass has counted for a while, and not every pilot flies even laps.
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
        const bool down = learned_ && sum / n > usual_ - kDown;
        if (n < need || (!down && !even(passes + n - need, need))) {
            from = best + 1;
            continue;
        }
        settle(sum / n);
        // From before a break: it helped to tell the top, but is no lap of these.
        uint8_t first = 0;
        for (uint8_t i = 1; i < n; ++i)
            if (passes[i].us - passes[i - 1].us > kLongestLapUs) first = i;
        count_ = releasing_ = n - first;
        memcpy(humps_, passes + first, count_ * sizeof humps_[0]);
        for (unsigned i = 0; i < count_; ++i) counted(humps_[i].us);
        return true;
    }
    return false;
}

// The next one to report: there is one.
bool AutoFinder::take(Pass* out) {
    *out = {humps_[0].us, (float)humps_[0].top, releasing_ != 0};
    if (releasing_) --releasing_;
    ready_ = false;
    memmove(humps_, humps_ + 1, --count_ * sizeof humps_[0]);
    return true;
}

}  // namespace detect
