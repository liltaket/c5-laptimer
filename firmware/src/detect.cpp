#include "detect.h"

#include <math.h>
#include <string.h>

namespace detect {
namespace {

constexpr uint8_t kStoredVersion = 2;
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
    p[0] = s.adapt ? 1 : 0;
    put16(p + 1, s.sens);
    put16(p + 3, s.drop);
}

bool getSettings(const uint8_t* p, Settings* s) {
    if (p[0] > 1) return false;
    Settings v;
    v.adapt = p[0];
    v.sens = get16(p + 1);
    v.drop = get16(p + 3);
    if (!v.valid()) return false;
    *s = v;
    return true;
}

}  // namespace

const char* modeName(Mode m) {
    switch (m) {
    case Mode::Manual: return "manual";
    case Mode::Auto: return "auto";
    case Mode::Tuned: return "tuned";
    }
    return "manual";
}

const char* stateName(SeatState s) {
    switch (s) {
    case SeatState::Off: return nullptr;
    case SeatState::Learning: return "learning";
    case SeatState::Ok: return "ok";
    case SeatState::Unsure: return "unsure";
    }
    return nullptr;
}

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
    common_ = Common{};
    for (auto& s : seats_) s = Seat{};
    dirty_ = false;
    uint8_t blob[kStoredSize];
    if (store_ && store_->load(blob, sizeof blob) && restore(blob, sizeof blob)) return;
    uint16_t drop;
    if (store_ && store_->loadLegacyDrop(&drop) && drop >= kMinDrop && drop <= kMaxDrop) {
        common_.set.drop = drop;
        dirty_ = true;   // from now on in the new store
    }
}

const Settings& Detector::settings(unsigned seat) const {
    if (seat >= kSeats || common_.linked || !seats_[seat].own) return common_.set;
    return seats_[seat].set;
}

void Detector::setLinked(bool linked) {
    common_.linked = linked;
    if (linked)
        for (auto& s : seats_) s.own = false;
    dirty_ = true;
}

void Detector::setMode(Mode m) {
    if (m == common_.mode) return;
    common_.mode = m;
    for (auto& s : seats_) {
        clear(s);
        s.autoFinder.reset();
        s.lastConfidence = 0;
        if (s.cal == Cal::Floor || s.cal == Cal::Fly || s.cal == Cal::Failed) s.cal = settledCal(s);
        s.error = CalError::None;
    }
    dirty_ = true;
}

// No pass under way, and the next one needs the signal low first.
void Detector::clear(Seat& s) {
    s.phase = Phase::Clear;
    s.armed = false;
    s.autoFinder.stop();
    s.found = s.offLaps = 0;
}

bool Detector::setShared(const Settings& s) {
    if (!s.valid()) return false;
    common_.set = s;
    dirty_ = true;
    return true;
}

bool Detector::setOwn(unsigned seat, bool own) {
    if (seat >= kSeats) return false;
    Seat& s = seats_[seat];
    if (own && !s.own) s.set = common_.set;
    s.own = own;
    if (own) common_.linked = false;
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

bool Detector::calibrate(uint8_t seatMask, Step step, uint64_t nowUs) {
    if (step != Step::Cancel && common_.mode != Mode::Tuned) return false;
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
    return true;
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
    if (c.calibrate) return calibrate(c.seats, c.step, nowUs);
    if (c.has & Change::kMode) setMode(c.mode);
    if (c.has & Change::kLinked) setLinked(c.linked);
    bool ok = true;
    auto patch = [&c](Settings s) {
        if (c.has & Change::kAdapt) s.adapt = c.adapt;
        if (c.has & Change::kSens) s.sens = c.sens;
        if (c.has & Change::kDrop) s.drop = c.drop;
        return s;
    };
    const uint8_t setFields = Change::kAdapt | Change::kSens | Change::kDrop;
    if (c.seat < 0) {
        if (c.has & setFields) ok = setShared(patch(common_.set));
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

void Detector::tick(uint64_t nowUs, bool maySave, bool liveTime) {
    if (liveTime && !liveTime_) liveTimeUs_ = nowUs;
    liveTime_ = liveTime;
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
    if (common_.mode == Mode::Manual) return threshold;
    if (common_.mode == Mode::Auto) return s.autoFinder.learned() ? s.autoFinder.lowestTop() : NAN;
    const Settings& set = settings((unsigned)(&s - seats_));
    float e = threshold;
    if (s.hasCalPeak || (s.hasPeak && s.peak - set.sens < threshold)) e = s.peak - set.sens;
    if (s.hasFloor && e < s.floor + kMinEnterOverFloor) e = s.floor + kMinEnterOverFloor;
    return e;
}

float Detector::exitFor(const Seat& s, float enter) const {
    if (common_.mode == Mode::Auto) return NAN;
    const bool tuned = common_.mode == Mode::Tuned;
    float x = enter - (tuned ? settings((unsigned)(&s - seats_)).drop : common_.set.drop);
    if (tuned && s.hasFloor && x < s.floor + kMinExitOverFloor) x = s.floor + kMinExitOverFloor;
    return x < 0 ? 0 : x;
}

float Detector::enter(unsigned seat, float threshold) const {
    if (seat >= kSeats) return threshold;
    const float e = enterFor(seats_[seat], threshold);
    return isnan(e) ? kNoLevel : e;
}

SeatView Detector::view(unsigned seat) const {
    SeatView v = {};
    if (seat >= kSeats) return v;
    const Seat& s = seats_[seat];
    v.own = s.own;
    v.set = s.set;
    v.state = stateOf(s);
    v.held = common_.mode == Mode::Auto ? (uint8_t)s.autoFinder.held() : 0;
    if (s.sampled) {
        v.enter = enterFor(s, s.threshold);
        v.exit = exitFor(s, v.enter);
        v.atThreshold = common_.mode != Mode::Auto && v.enter == s.threshold;
    } else {
        v.enter = v.exit = NAN;
    }
    v.floor = s.hasFloor ? s.floor : NAN;
    if (common_.mode == Mode::Auto) v.peak = s.autoFinder.learned() ? s.autoFinder.usualTop() : NAN;
    else v.peak = s.hasPeak ? s.peak : NAN;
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
    const uint64_t span = s.endUs - s.passUs;
    s.phase = Phase::Clear;
    if (span < kMinPassUs) {
        // A touch of noise on the way up is no pass, and must not use up the
        // pass still to come: armed again at once.
        s.armed = true;
        return false;
    }

    // How sure: how far the top cleared the start, against what this seat's
    // passes usually clear it by.
    const Settings& set = settings((unsigned)(&s - seats_));
    const float usual = s.hasPeak ? (float)set.sens : 6 * kDb;
    const float top = s.shape.top();
    float c = 0.4f + 0.6f * clampf((top - enter) / usual, 0, 1);
    if (span < 2 * kMinPassUs) c *= 0.5f;
    if (span > kLongPassUs) c *= 0.5f;
    if (s.lobes > 2) c *= 0.8f;
    const uint8_t confidence = (uint8_t)lroundf(100 * c);
    s.lastConfidence = confidence;

    out->peakUs = s.shape.time(enter, s.endUs);
    out->peak = (uint16_t)top;
    if (set.adapt && confidence >= kLearnConfidence) learn(s, top);
    return true;
}

bool Detector::sample(unsigned seat, uint16_t wire, uint64_t tUs, float threshold, laprf::PassFinder::Pass* out) {
    if (seat >= kSeats) return false;
    Seat& s = seats_[seat];
    const uint64_t sinceUs = s.sampled && tUs > s.lastUs ? tUs - s.lastUs : 0, dtUs = sinceUs > 200000 ? 200000 : sinceUs;
    s.sampled = true;
    s.lastUs = tUs;
    s.last = wire;
    s.threshold = threshold;
    const bool tuned = common_.mode == Mode::Tuned;
    if (!tuned && s.phase == Phase::Clear) trackFloor(s, wire, dtUs);   // to show it
    if (common_.mode == Mode::Auto) return sampleAuto(s, wire, tUs, out);
    const bool pass = tuned ? sampleTuned(s, wire, tUs, dtUs, out) : sampleManual(s, wire, tUs, out);
    if (pass) {
        // Two so close are one to the LapRF core (its minimum lap).
        if (s.found < 0xFF && (!s.found || out->peakUs - s.foundUs > kSamePassUs)) ++s.found;
        s.foundUs = out->peakUs;
    }
    s.autoFinder.sample(wire, tUs, strongestOther(s, tUs), nullptr);
    AutoFinder::Pass seen;
    if (s.autoFinder.next(&seen)) agree(s, seen);
    return pass;
}

bool Detector::sampleManual(Seat& s, uint16_t wire, uint64_t tUs, laprf::PassFinder::Pass* out) {
    const float ex = exitFor(s, s.threshold);
    if (s.phase == Phase::Crossing) {
        if (wire > s.top) {
            s.top = wire;
            s.topFirstUs = s.topLastUs = tUs;
        } else if (wire == s.top) {
            s.topLastUs = tUs;
        }
        if (wire > ex) return false;
        s.phase = Phase::Clear;
        s.armed = true;
        out->peakUs = s.topFirstUs + (s.topLastUs - s.topFirstUs) / 2;
        out->peak = s.top;
        return true;
    }
    if (wire <= ex) {
        s.armed = true;
    } else if (wire > s.threshold) {
        if (s.armed) {
            s.phase = Phase::Crossing;
            s.top = wire;
            s.topFirstUs = s.topLastUs = tUs;
        }
        s.armed = false;
    }
    return false;
}

bool Detector::sampleTuned(Seat& s, uint16_t wire, uint64_t tUs, uint64_t dtUs, laprf::PassFinder::Pass* out) {
    const float x = wire;
    calibrationSample(s, x, tUs);
    const float e = enterFor(s, s.threshold);
    const float ex = exitFor(s, e);
    switch (s.phase) {
    case Phase::Clear:
        trackFloor(s, x, dtUs);
        if (x <= ex) s.armed = true;
        if (!s.armed || x <= e) return false;
        s.phase = Phase::Crossing;
        s.armed = false;
        s.passUs = s.endUs = tUs;
        s.lobes = 1;
        s.shape.begin(tUs);
        s.shape.push(wire, tUs);
        return false;
    case Phase::Crossing:
        if (x <= ex) {
            s.phase = Phase::Holding;
            s.endUs = tUs;
            return false;
        }
        s.shape.push(wire, tUs);
        return false;
    case Phase::Holding:
        if (x > e) {
            s.phase = Phase::Crossing;
            ++s.lobes;
            s.shape.push(wire, tUs);
            return false;
        }
        if (tUs - s.endUs < kMergeUs) return false;
        s.armed = x <= ex;
        return finish(s, e, out);
    }
    return false;
}

bool Detector::sampleAuto(Seat& s, uint16_t wire, uint64_t tUs, laprf::PassFinder::Pass* out) {
    s.autoFinder.sample(wire, tUs, strongestOther(s, tUs), &s.shape);
    AutoFinder::Pass p;
    if (!s.autoFinder.next(&p)) return false;
    if (p.held && liveTime_ && p.us + kBeforeRaceUs < liveTimeUs_) return false;
    out->peakUs = p.us;
    out->peak = (uint16_t)p.top;
    return true;
}

// The Auto finder saw a pass: whether the mode found exactly one for the lap
// that ended with it. The passes it learned from come late, and judge none.
void Detector::agree(Seat& s, const AutoFinder::Pass& p) {
    const uint64_t apart = s.foundUs > p.us ? s.foundUs - p.us : p.us - s.foundUs;
    const bool same = s.found && apart <= kSamePassUs;
    if (!p.held) {
        const unsigned before = s.found - (same ? 1 : 0);
        if (before == 1) s.offLaps = 0;
        else if (s.offLaps < kUnsureLaps) ++s.offLaps;
    }
    s.found = same ? 1 : 0;
}

SeatState Detector::stateOf(const Seat& s) const {
    if (!s.sampled) return SeatState::Off;
    if (common_.mode != Mode::Auto) return s.offLaps >= kUnsureLaps ? SeatState::Unsure : SeatState::Ok;
    if (!s.autoFinder.learned()) return SeatState::Learning;
    return s.autoFinder.lost(s.lastUs) ? SeatState::Unsure : SeatState::Ok;
}

void Detector::stop(unsigned seat, bool armed) {
    if (seat >= kSeats) return;
    seats_[seat].phase = Phase::Clear;
    seats_[seat].armed = armed;
    seats_[seat].autoFinder.stop();
}

void Detector::forget(Seat& s) {
    s.hasFloor = s.hasCalFloor = s.hasPeak = s.hasCalPeak = false;
    s.cal = Cal::Idle;
    s.error = CalError::None;
    s.hasCalAt = false;
    clear(s);
    s.autoFinder.reset();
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
    out[n++] = (uint8_t)((common_.linked ? 1 : 0) | (uint8_t)common_.mode << 1);
    putSettings(out + n, common_.set);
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
    if (size != kStoredSize || in[0] != kStoredVersion || in[1] >> 1 > (uint8_t)Mode::Tuned) return false;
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
    common_.mode = (Mode)(in[1] >> 1);
    common_.linked = in[1] & 1;
    common_.set = shared;
    for (unsigned i = 0; i < kSeats; ++i) seats_[i] = seats[i];
    return true;
}

}  // namespace detect
