#include "detect.h"

#include <math.h>
#include <string.h>

namespace detect {
namespace {

constexpr uint8_t kStoredVersion = 1;
constexpr uint16_t kNone = 0xFFFF;

float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

void put16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

uint16_t level16(bool has, float v) {
    if (!has) return kNone;
    return (uint16_t)clampf(lroundf(v), 0, kNone - 1);
}

void putSettings(uint8_t* p, const Settings& s) {
    p[0] = (uint8_t)((s.autoOn ? 1 : 0) | (s.adapt ? 2 : 0));
    put16(p + 1, s.sens);
    put16(p + 3, s.drop);
}

bool getSettings(const uint8_t* p, Settings* s) {
    if (p[0] & ~3u) return false;
    Settings v;
    v.autoOn = p[0] & 1;
    v.adapt = p[0] & 2;
    v.sens = get16(p + 1);
    v.drop = get16(p + 3);
    if (!v.valid()) return false;
    *s = v;
    return true;
}

}  // namespace

const char* calName(Cal c) {
    switch (c) {
    case Cal::Idle: return "idle";
    case Cal::Floor: return "floor";
    case Cal::Fly: return "fly";
    case Cal::Done: return "done";
    case Cal::Failed: return "failed";
    }
    return "idle";
}

const char* calErrorName(CalError e) {
    switch (e) {
    case CalError::None: return nullptr;
    case CalError::Signal: return "signal";
    case CalError::Timeout: return "timeout";
    }
    return nullptr;
}

void Detector::begin() {
    linked_ = true;
    shared_ = Settings{};
    for (auto& s : seats_) s = Seat{};
    dirty_ = false;
    uint8_t blob[kStoredSize];
    if (store_ && store_->load(blob, sizeof blob) && restore(blob, sizeof blob)) return;
    uint16_t drop;
    if (store_ && store_->loadLegacyDrop(&drop) && drop >= kMinDrop && drop <= kMaxDrop) {
        shared_.drop = drop;
        dirty_ = true;   // from now on in the new store
    }
}

const Settings& Detector::settings(unsigned seat) const {
    if (seat >= kSeats || linked_ || !seats_[seat].own) return shared_;
    return seats_[seat].set;
}

void Detector::setLinked(bool linked) {
    linked_ = linked;
    if (linked)
        for (auto& s : seats_) s.own = false;
    dirty_ = true;
}

bool Detector::setShared(const Settings& s) {
    if (!s.valid()) return false;
    shared_ = s;
    dirty_ = true;
    return true;
}

bool Detector::setOwn(unsigned seat, bool own) {
    if (seat >= kSeats) return false;
    Seat& s = seats_[seat];
    if (own && !s.own) s.set = shared_;
    s.own = own;
    if (own) linked_ = false;
    dirty_ = true;
    return true;
}

bool Detector::setOwnSettings(unsigned seat, const Settings& s) {
    if (seat >= kSeats || !s.valid()) return false;
    seats_[seat].set = s;
    dirty_ = true;
    return true;
}

bool Detector::setPeak(unsigned seat, uint16_t wire) {
    if (seat >= kSeats || wire > 4095) return false;
    Seat& s = seats_[seat];
    s.hasPeak = s.hasCalPeak = wire != 0;
    s.peak = s.calPeak = wire;
    // Set by hand, it needs no fly-through.
    if (s.cal != Cal::Floor && (s.cal != Cal::Fly || wire)) s.cal = settledCal(s);
    dirty_ = true;
    return true;
}

Cal Detector::settledCal(const Seat& s) const {
    return s.hasCalFloor || s.hasCalPeak ? Cal::Done : Cal::Idle;
}

void Detector::calibrate(uint8_t seatMask, Step step, uint64_t nowUs) {
    for (unsigned i = 0; i < kSeats; ++i) {
        if (!(seatMask & (1u << i))) continue;
        Seat& s = seats_[i];
        s.error = CalError::None;
        if (step == Step::Cancel) {
            if (s.cal == Cal::Floor || s.cal == Cal::Fly || s.cal == Cal::Failed) s.cal = settledCal(s);
            continue;
        }
        s.cal = step == Step::Floor ? Cal::Floor : Cal::Fly;
        s.calStartUs = nowUs;
        s.calSum = 0;
        s.calCount = 0;
        s.calMax = 0;
        if (step == Step::Fly) startFly(s, nowUs);
    }
}

void Detector::startFly(Seat& s, uint64_t tUs) {
    s.cal = Cal::Fly;
    s.calStartUs = tUs;
    s.calMax = 0;
    s.calReady = false;
    s.calHighUs = s.calLowUs = 0;
}

float Detector::strongestOther(const Seat& s, uint64_t tUs) const {
    float level = 0;
    for (const auto& o : seats_)
        if (&o != &s && o.sampled && o.last > level && (tUs < o.lastUs || tUs - o.lastUs < kLeakFreshUs)) level = o.last;
    return level;
}

bool Detector::apply(const Change& c, uint64_t nowUs) {
    if (c.calibrate) {
        calibrate(c.seats, c.step, nowUs);
        return true;
    }
    if (c.has & Change::kLinked) setLinked(c.linked);
    bool ok = true;
    auto patch = [&c](Settings s) {
        if (c.has & Change::kAuto) s.autoOn = c.autoOn;
        if (c.has & Change::kAdapt) s.adapt = c.adapt;
        if (c.has & Change::kSens) s.sens = c.sens;
        if (c.has & Change::kDrop) s.drop = c.drop;
        return s;
    };
    const uint8_t setFields = Change::kAuto | Change::kAdapt | Change::kSens | Change::kDrop;
    if (c.seat < 0) {
        if (c.has & setFields) ok = setShared(patch(shared_));
        return ok;
    }
    const unsigned seat = (unsigned)c.seat;
    if (seat >= kSeats) return false;
    if (c.has & Change::kOwn) setOwn(seat, c.own);
    // After own=1 copied the shared set.
    if (c.has & setFields) ok = setOwnSettings(seat, patch(seats_[seat].set));
    if (c.has & Change::kPeak) ok = setPeak(seat, c.peak) && ok;
    return ok;
}

void Detector::tick(uint64_t nowUs, bool maySave) {
    for (auto& s : seats_) {
        if (s.cal != Cal::Floor && s.cal != Cal::Fly) continue;
        if (nowUs < s.calStartUs) continue;
        // A floor step without readings (the seat is off): a little grace
        // past its length for the last reading to arrive.
        const uint64_t limit = s.cal == Cal::Floor ? kFloorCalUs + 1000000 : kFlyCalUs;
        if (nowUs - s.calStartUs > limit) {
            s.cal = Cal::Failed;
            s.error = CalError::Timeout;
        }
    }
    // A failed save stays due and is tried again kSaveRetryUs later.
    if (dirty_ && maySave && store_ && (!saveFailed_ || nowUs - failedSaveUs_ >= kSaveRetryUs)) {
        uint8_t blob[kStoredSize];
        const size_t n = serialize(blob);
        saveFailed_ = !store_->save(blob, n);
        if (saveFailed_) {
            failedSaveUs_ = nowUs;
            ++saveFailures_;
        } else {
            dirty_ = false;
        }
    }
}

float Detector::enterFor(const Seat& s, float threshold) const {
    const Settings& set = settings((unsigned)(&s - seats_));
    if (!set.autoOn) return threshold;
    float e = threshold;
    if (s.hasCalPeak || (s.hasPeak && s.peak - set.sens < threshold)) e = s.peak - set.sens;
    if (s.hasFloor && e < s.floor + kMinEnterOverFloor) e = s.floor + kMinEnterOverFloor;
    return e;
}

float Detector::exitFor(const Seat& s, float enter) const {
    const Settings& set = settings((unsigned)(&s - seats_));
    float x = enter - set.drop;
    if (set.autoOn && s.hasFloor && x < s.floor + kMinExitOverFloor) x = s.floor + kMinExitOverFloor;
    return x < 0 ? 0 : x;
}

float Detector::enter(unsigned seat, float threshold) const {
    return seat < kSeats ? enterFor(seats_[seat], threshold) : threshold;
}

SeatView Detector::view(unsigned seat) const {
    SeatView v = {};
    if (seat >= kSeats) return v;
    const Seat& s = seats_[seat];
    v.own = s.own;
    v.set = s.set;
    if (s.sampled) {
        v.enter = enterFor(s, s.threshold);
        v.exit = exitFor(s, v.enter);
        v.atThreshold = v.enter == s.threshold;
    } else {
        v.enter = v.exit = NAN;
    }
    v.floor = s.hasFloor ? s.floor : NAN;
    v.peak = s.hasPeak ? s.peak : NAN;
    v.cal = s.cal;
    v.error = s.error;
    v.hasCalAt = s.hasCalAt;
    v.calAtUs = s.calAtUs;
    v.lastConfidence = s.lastConfidence;
    return v;
}

void Detector::trackFloor(Seat& s, float x, uint64_t dtUs) {
    if (!s.hasFloor) {
        s.hasFloor = true;
        s.floor = x;
    } else if (x < s.floor) {
        float k = (float)dtUs / kFloorFallUs;
        s.floor += (x - s.floor) * (k > 1 ? 1 : k);
    } else {
        float up = kFloorRisePerS * (float)dtUs / 1e6f;
        s.floor += x - s.floor < up ? x - s.floor : up;
    }
    if (s.hasCalFloor && s.floor > s.calFloor + kFloorMaxRise) s.floor = s.calFloor + kFloorMaxRise;
}

void Detector::calibrationSample(Seat& s, float x, uint64_t tUs) {
    // The middle one of the last three readings: a burst of noise in one of
    // them is no transmitter.
    const float a = s.calLast[0], b = s.calLast[1];
    s.calLast[0] = b;
    s.calLast[1] = x;
    x = fmaxf(fminf(a, b), fminf(fmaxf(a, b), x));
    if (s.cal != Cal::Floor && s.cal != Cal::Fly) return;
    if (tUs < s.calStartUs) return;   // a reading from before the command
    if (s.cal == Cal::Floor) {
        s.calSum += x;
        ++s.calCount;
        if (x > s.calMax) s.calMax = x;
        if (tUs - s.calStartUs < kFloorCalUs) return;
        const float mean = (float)(s.calSum / s.calCount);
        if (s.calMax - mean > kFloorCalSpread) {
            s.cal = Cal::Failed;
            s.error = CalError::Signal;
            return;
        }
        s.hasFloor = s.hasCalFloor = true;
        s.floor = s.calFloor = mean;
        dirty_ = true;
        startFly(s, tUs);
        return;
    }
    // The fly-through: a rise from low to a peak high enough to be a drone at
    // the gate, over once the level has stayed halfway down to the floor for
    // kMergeUs: the two lobes of a low pass are one fly-through.
    if (!s.hasFloor) return;
    const float low = s.floor + kFlyMinHeight;
    if (!s.calReady || (!s.calHighUs && x < low)) {
        // At the start of the step, and after a rise that was not one.
        if (x >= low) s.calLowUs = 0;
        else if (!s.calLowUs) s.calLowUs = tUs;
        else if (tUs - s.calLowUs >= kMergeUs) s.calReady = true;
        return;
    }
    if (!s.calHighUs) {
        s.calHighUs = tUs;
        s.calMax = 0;
    }
    if (x > s.calMax) {
        s.calMax = x;
        s.calOther = strongestOther(s, tUs);
    }
    if (x > s.floor + (s.calMax - s.floor) / 2) {
        s.calLowUs = 0;
        return;
    }
    if (!s.calLowUs) s.calLowUs = tUs;
    if (tUs - s.calLowUs < kMergeUs) return;
    const uint64_t highUs = s.calLowUs - s.calHighUs;
    if (highUs < kMinPassUs || highUs > kFlyMaxUs || s.calOther > s.calMax + kLeakDb) {
        s.calReady = false;
        s.calHighUs = s.calLowUs = 0;
        return;
    }
    s.hasPeak = s.hasCalPeak = true;
    s.peak = s.calPeak = s.calMax;
    s.cal = Cal::Done;
    s.hasCalAt = true;
    s.calAtUs = tUs;
    dirty_ = true;
}

void Detector::beginPoints(Seat& s, uint64_t tUs) {
    s.count = s.pending = 0;
    s.pendingUs = s.pendingLevel = 0;
    s.stride = 1;
    s.startUs = tUs;
}

// Keeps the readings within kTopUs of the highest; `outside` is the highest
// level of those left out.
void Detector::push(Seat& s, uint16_t level, uint64_t tUs) {
    if (level > s.top) {
        if (tUs - s.topUs > kTopUs) {
            // Everything until now was the wait before the pass.
            s.outside = s.top;
            beginPoints(s, tUs);
        }
        s.top = level;
        s.topUs = tUs;
        unsigned old = 0;
        while (old < s.count && s.startUs + s.pointUs[old] + kTopUs < tUs) {
            if (s.pointLevel[old] > s.outside) s.outside = s.pointLevel[old];
            ++old;
        }
        if (old) {
            s.count -= old;
            memmove(s.pointUs, s.pointUs + old, s.count * sizeof s.pointUs[0]);
            memmove(s.pointLevel, s.pointLevel + old, s.count * sizeof s.pointLevel[0]);
        }
    } else if (tUs - s.topUs > kTopUs) {
        if (level > s.outside) s.outside = level;
        return;
    }
    const uint64_t at = tUs - s.startUs;
    s.pendingUs += at > 0xFFFFFFFFull ? 0xFFFFFFFFull : at;
    s.pendingLevel += level;
    if (++s.pending >= s.stride) flushPoint(s);
}

// A point is the mean time and level of its readings: noise averages out of
// the pass's shape instead of picking each point's time.
void Detector::flushPoint(Seat& s) {
    if (!s.pending) return;
    const uint32_t us = (uint32_t)(s.pendingUs / s.pending);
    const uint16_t level = (uint16_t)((s.pendingLevel + s.pending / 2) / s.pending);
    s.pending = 0;
    s.pendingUs = s.pendingLevel = 0;
    if (s.count == kPoints) {
        // Full: each pair becomes one point, and from now on a point takes
        // twice as many readings.
        for (unsigned i = 0; i < kPoints / 2; ++i) {
            const unsigned a = 2 * i, b = a + 1;
            s.pointLevel[i] = (uint16_t)((s.pointLevel[a] + s.pointLevel[b] + 1) / 2);
            s.pointUs[i] = (uint32_t)(((uint64_t)s.pointUs[a] + s.pointUs[b]) / 2);
        }
        s.count = kPoints / 2;
        s.stride *= 2;
    }
    s.pointLevel[s.count] = level;
    s.pointUs[s.count] = us;
    ++s.count;
}

void Detector::learn(Seat& s, float passPeak) {
    if (!s.hasPeak) {
        s.hasPeak = true;
        s.peak = passPeak;
    } else {
        s.peak += clampf((passPeak - s.peak) / 4, -kPeakStep, kPeakStep);
    }
    if (s.hasCalPeak) s.peak = clampf(s.peak, s.calPeak - kPeakRange, s.calPeak + kPeakRange);
}

bool Detector::finish(Seat& s, float enter, laprf::PassFinder::Pass* out) {
    flushPoint(s);   // the last readings, short of a whole point
    const uint64_t span = s.endUs - s.passUs;
    s.phase = Phase::Clear;
    if (span < kMinPassUs || !s.count) {
        // A touch of noise on the way up is no pass, and must not use up the
        // pass still to come: armed again at once.
        s.armed = true;
        return false;
    }

    // The time: the centroid of the pass above its start, each point
    // weighted by its height over the start. The whole shape counts, so the
    // two lobes of a low pass weigh alike whichever reads higher. What was
    // left out (push) cuts the shape off at its level on both sides, or that
    // side would pull the time towards it. After a wait before the pass only
    // the top counts: the way from there to the gate is slow, the way on is not.
    // A pass barely over its start can have every averaged point under it:
    // then its highest point.
    const float topOnly = s.top - kTopDb;
    const bool waited = s.outside > 0 && s.endUs - s.topUs < kTopUs;
    const float cut = waited || s.outside > topOnly ? topOnly : s.outside;
    const float base = cut > enter ? cut : enter;
    double w = 0, wt = 0;
    unsigned highest = 0;
    for (unsigned i = 0; i < s.count; ++i) {
        if (s.pointLevel[i] > s.pointLevel[highest]) highest = i;
        const float above = (float)s.pointLevel[i] - base;
        if (above <= 0) continue;
        w += above;
        wt += above * (double)s.pointUs[i];
    }
    const uint64_t peakUs = s.startUs + (w > 0 ? (uint64_t)llround(wt / w) : s.pointUs[highest]);

    // How sure: how far the top cleared the start, against what this seat's
    // passes usually clear it by.
    const Settings& set = settings((unsigned)(&s - seats_));
    const float usual = set.autoOn && s.hasPeak ? (float)set.sens : 6 * kDb;
    float c = 0.4f + 0.6f * clampf((s.top - enter) / usual, 0, 1);
    if (span < 2 * kMinPassUs) c *= 0.5f;
    if (span > kLongPassUs) c *= 0.5f;
    if (s.lobes > 2) c *= 0.8f;
    const uint8_t confidence = (uint8_t)lroundf(100 * c);
    s.lastConfidence = confidence;
    if (set.adapt && confidence >= kLearnConfidence) learn(s, s.top);

    out->peakUs = peakUs;
    out->peak = (uint16_t)clampf(lroundf(s.top), 0, 0xFFFF);
    return true;
}

bool Detector::sample(unsigned seat, uint16_t wire, uint64_t tUs, float threshold, laprf::PassFinder::Pass* out) {
    if (seat >= kSeats) return false;
    Seat& s = seats_[seat];
    const uint64_t dtUs = s.sampled && tUs > s.lastUs ? tUs - s.lastUs : 0;
    s.sampled = true;
    s.lastUs = tUs;
    s.last = wire;
    s.threshold = threshold;
    const float x = wire;
    calibrationSample(s, x, tUs);
    const float e = enterFor(s, threshold);
    const float ex = exitFor(s, e);

    switch (s.phase) {
    case Phase::Clear:
        trackFloor(s, x, dtUs > 200000 ? 200000 : dtUs);
        if (x <= ex) s.armed = true;
        if (!s.armed || x <= e) return false;
        s.phase = Phase::Crossing;
        s.armed = false;
        s.passUs = s.endUs = s.topUs = tUs;
        s.top = x;
        s.outside = 0;
        s.lobes = 1;
        beginPoints(s, tUs);
        push(s, wire, tUs);
        return false;
    case Phase::Crossing:
        if (x <= ex) {
            s.phase = Phase::Holding;
            s.endUs = tUs;
            return false;
        }
        push(s, wire, tUs);
        return false;
    case Phase::Holding:
        if (x > e) {
            s.phase = Phase::Crossing;
            ++s.lobes;
            push(s, wire, tUs);
            return false;
        }
        if (tUs - s.endUs < kMergeUs) return false;
        s.armed = x <= ex;
        return finish(s, e, out);
    }
    return false;
}

void Detector::stop(unsigned seat, bool armed) {
    if (seat >= kSeats) return;
    seats_[seat].phase = Phase::Clear;
    seats_[seat].armed = armed;
}

void Detector::forget(Seat& s) {
    s.hasFloor = s.hasCalFloor = s.hasPeak = s.hasCalPeak = false;
    s.cal = Cal::Idle;
    s.error = CalError::None;
    s.hasCalAt = false;
    s.phase = Phase::Clear;
    s.armed = false;
    s.sampled = false;
}

void Detector::retuned(unsigned seat) {
    if (seat >= kSeats) return;
    Seat& s = seats_[seat];
    const bool had = s.hasCalFloor || s.hasCalPeak;
    forget(s);
    if (had) dirty_ = true;
}

size_t Detector::serialize(uint8_t* out) const {
    size_t n = 0;
    out[n++] = kStoredVersion;
    out[n++] = linked_ ? 1 : 0;
    putSettings(out + n, shared_);
    n += 5;
    for (const auto& s : seats_) {
        out[n++] = s.own ? 1 : 0;
        putSettings(out + n, s.set);
        n += 5;
        put16(out + n, level16(s.hasCalFloor, s.calFloor));
        n += 2;
        put16(out + n, level16(s.hasCalPeak, s.calPeak));
        n += 2;
    }
    put16(out + n, laprf::crc16Arc(out, n));
    return n + 2;
}

bool Detector::restore(const uint8_t* in, size_t size) {
    if (size != kStoredSize || in[0] != kStoredVersion || in[1] > 1) return false;
    if (get16(in + size - 2) != laprf::crc16Arc(in, size - 2)) return false;
    Settings shared;
    if (!getSettings(in + 2, &shared)) return false;
    Seat seats[kSeats];
    size_t n = 7;
    for (auto& s : seats) {
        if (in[n] > 1 || !getSettings(in + n + 1, &s.set)) return false;
        s.own = in[n];
        const uint16_t f = get16(in + n + 6), p = get16(in + n + 8);
        s.hasFloor = s.hasCalFloor = f != kNone;
        s.floor = s.calFloor = f;
        s.hasPeak = s.hasCalPeak = p != kNone;
        s.peak = s.calPeak = p;
        s.cal = settledCal(s);
        n += 10;
    }
    linked_ = in[1];
    shared_ = shared;
    for (unsigned i = 0; i < kSeats; ++i) seats_[i] = seats[i];
    return true;
}

}  // namespace detect
