#include "detect.h"

#include <math.h>
#include <string.h>

#include "bytes.h"

namespace detect {
namespace {

using bytes::get16;
using bytes::put16;

constexpr uint8_t kStoredVersion = 2;

void putSettings(uint8_t* p, const Settings& s) {
    p[0] = s.adapt ? 1 : 0;
    put16(p + 1, s.sens);
}

bool getSettings(const uint8_t* p, Settings* s) {
    if (p[0] > 1) return false;
    s->adapt = p[0];
    s->sens = get16(p + 1);
    return s->valid();
}

// A longer gap between two readings tells the floor no more than this.
constexpr uint32_t kLongestUs = 200000;
static_assert(kLongestUs < kFloorFallUs);

bool validDrop(uint16_t drop) { return drop >= kMinDrop && drop <= kMaxDrop; }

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
    case Cal::Fly: return "fly";
    case Cal::Done: return "done";
    case Cal::Failed: return "failed";
    }
    return "idle";
}

void Detector::begin() {
    common_ = Common{};
    for (auto& s : seats_) s = Seat{};
    dirty_ = guest_ = false;
    uint8_t blob[kStoredSize];
    if (store_ && store_->load(blob, sizeof blob) && restore(blob)) return;
    uint16_t drop;
    if (store_ && store_->loadLegacyDrop(&drop) && validDrop(drop)) {
        common_.drop = drop;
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
        s.finder.reset();
        if (s.cal != Cal::Done) s.cal = s.known ? Cal::Done : Cal::Idle;
    }
    dirty_ = true;
}

// No pass under way, and the next one needs the signal low first.
void Detector::clear(Seat& s) {
    s.crossing = s.armed = false;
    s.waits = Seat::Wait::No;
    s.finder.stop();
    s.found = s.offLaps = 0;
    s.judge = PassJudge();
}

bool Detector::setShared(const Settings& s) {
    if (!s.valid()) return false;
    common_.set = s;
    dirty_ = true;
    return true;
}

bool Detector::setDrop(uint16_t drop) {
    if (!validDrop(drop)) return false;
    common_.drop = drop;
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
    s.known = wire;
    if (common_.mode == Mode::Tuned) s.finder.reset();
    // Set by hand, it needs no fly-through.
    if (s.cal != Cal::Fly || wire) s.cal = wire ? Cal::Done : Cal::Idle;
    dirty_ = true;
    return true;
}

bool Detector::calibrate(uint8_t seatMask, Step step, uint64_t nowUs) {
    if (step != Step::Cancel && common_.mode != Mode::Tuned) return false;
    for (unsigned i = 0; i < kSeats; ++i) {
        if (!(seatMask & (1u << i))) continue;
        Seat& s = seats_[i];
        s.cal = step == Step::Fly ? Cal::Fly : s.known ? Cal::Done : Cal::Idle;
        s.calStartUs = nowUs;
    }
    return true;
}

uint16_t Detector::strongestOther(const Seat& s, uint64_t tUs) const {
    uint16_t level = 0;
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
        return s;
    };
    const uint8_t setFields = Change::kAdapt | Change::kSens;
    if (c.has & Change::kDrop) ok = setDrop(c.drop);
    if (c.seat < 0) {
        if (c.has & setFields) ok = setShared(patch(common_.set)) && ok;
        return ok;
    }
    const unsigned seat = (unsigned)c.seat;
    if (seat >= kSeats) return false;
    if (c.has & Change::kOwn) setOwn(seat, c.own);
    // After own=1 copied the shared set.
    if (c.has & setFields) ok = setOwnSettings(seat, patch(seats_[seat].set)) && ok;
    if (c.has & Change::kPeak) ok = setPeak(seat, c.peak) && ok;
    return ok;
}

void Detector::tick(uint64_t nowUs, bool maySave, bool liveTime) {
    if (liveTime && !liveTime_) liveTimeUs_ = nowUs;
    liveTime_ = liveTime;
    const bool round = liveTime || !maySave;
    if (round && !round_)
        for (auto& s : seats_) s.judge.round();
    round_ = round;
    for (auto& s : seats_)
        if (s.cal == Cal::Fly && nowUs > s.calStartUs + kFlyCalUs) s.cal = Cal::Failed;
    // A failed save stays due and is tried again kSaveRetryUs later.
    if (dirty_ && maySave && store_ && (!saveFailed_ || nowUs - failedSaveUs_ >= kSaveRetryUs)) {
        uint8_t blob[kStoredSize];
        if (!guest_) serialize(blob);
        saveFailed_ = !store_->save(guest_ ? owners_ : blob, kStoredSize);
        if (saveFailed_) {
            failedSaveUs_ = nowUs;
            ++saveFailures_;
        } else {
            dirty_ = false;
        }
    }
}

void Detector::guest(bool on) {
    if (on == guest_) return;
    if (on) serialize(owners_);
    guest_ = on;
    Kept kept[kSeats];
    Common common;
    if (on || !read(owners_, &common, kept)) return;
    setMode(common.mode);
    common_ = common;
    for (unsigned i = 0; i < kSeats; ++i) {
        Seat& s = seats_[i];
        s.own = kept[i].own;
        s.set = kept[i].set;
        if (s.known != kept[i].known) s.hasCalAt = false;
        s.known = kept[i].known;
        s.cal = s.known ? Cal::Done : Cal::Idle;
        // From the owner's fly-through on, not from the guest's passes.
        if (common.mode == Mode::Tuned && s.known) s.finder.reset();
    }
}

float Detector::exitFor(float threshold) const {
    const float x = threshold - common_.drop;
    return x < 0 ? 0 : x;
}

float Detector::enter(unsigned seat, float threshold) const {
    if (seat >= kSeats || common_.mode == Mode::Manual) return threshold;
    const AutoFinder& f = seats_[seat].finder;
    return f.learned() ? f.lowestTop() : kNoLevel;
}

SeatView Detector::view(unsigned seat) const {
    SeatView v = {};
    if (seat >= kSeats) return v;
    const Seat& s = seats_[seat];
    v.own = s.own;
    v.set = s.set;
    v.state = stateOf(s);
    const bool manual = common_.mode == Mode::Manual, learned = s.finder.learned();
    v.enter = v.exit = NAN;
    if (s.sampled && manual) {
        v.enter = s.threshold;
        v.exit = exitFor(s.threshold);
        v.atThreshold = true;
    } else if (s.sampled && learned) {
        v.enter = s.finder.lowestTop();
    }
    v.held = manual ? 0 : (uint8_t)s.finder.held(0, s.lastUs);
    v.heldTop = manual ? NAN : s.finder.heldTop(s.lastUs);
    v.floor = s.hasFloor ? s.floor : NAN;
    v.peak = learned ? s.finder.usualTop() : NAN;
    v.cal = s.cal;
    v.hasCalAt = s.hasCalAt;
    v.calAtUs = s.calAtUs;
    return v;
}

uint8_t Detector::holding(uint64_t sinceUs, uint64_t nowUs) const {
    uint8_t seats = 0;
    for (unsigned i = 0; i < kSeats; ++i) {
        const Seat& s = seats_[i];
        if (common_.mode == Mode::Manual ? (waiting(s, nowUs) && s.waitUs >= sinceUs) || s.judge.holds(sinceUs) : s.finder.held(sinceUs, nowUs) != 0)
            seats |= (uint8_t)(1u << i);
    }
    return seats;
}

// Not up during a pass; but down also then: under the noise Manual's never ends.
void Detector::trackFloor(Seat& s, uint32_t dtUs) {
    if (!s.hasFloor) {
        s.hasFloor = true;
        s.floor = s.last;
        return;
    }
    const float over = s.last - s.floor;
    if (over < 0) s.floor += over * ((float)dtUs / kFloorFallUs);
    else if (!s.crossing) s.floor += fminf(over, (float)dtUs / kFloorRiseUs);
}

bool Detector::sample(unsigned seat, uint16_t wire, uint64_t tUs, float threshold, laprf::PassFinder::Pass* out) {
    if (seat >= kSeats) return false;
    Seat& s = seats_[seat];
    const uint64_t agoUs = s.sampled && tUs > s.lastUs ? tUs - s.lastUs : 0;
    const uint32_t sinceUs = agoUs > AutoFinder::kGapUs ? AutoFinder::kGapUs : (uint32_t)agoUs;
    if (sinceUs > kWaitUs) s.waits = Seat::Wait::No;   // the seat was off
    s.sampled = true;
    s.lastUs = tUs;
    s.last = wire;
    s.threshold = threshold;
    trackFloor(s, sinceUs > kLongestUs ? kLongestUs : sinceUs);
    if (common_.mode != Mode::Manual) return sampleFinder(s, wire, tUs, sinceUs, out);
    if (sampleManual(s, wire, tUs, out)) {
        // Two so close are one to the LapRF core (its minimum lap).
        if (s.found < 0xFF && (!s.found || out->peakUs - s.foundUs > kSamePassUs)) ++s.found;
        s.foundUs = out->peakUs;
        if (s.waits == Seat::Wait::No) {   // else another dip of the same top
            s.waits = tUs - s.crossUs < kFlutterUs ? Seat::Wait::Flutter : Seat::Wait::Pass;
            s.waitUs = out->peakUs;
            s.waitTop = out->peak;
            s.waitFromUs = s.crossUs;
            s.waitFresh = s.fresh;
        }
    }
    AutoFinder::Hump hump;
    s.finder.sample(wire, tUs, sinceUs, strongestOther(s, tUs), s.shape, &hump);
    AutoFinder::Pass seen;
    if (s.finder.next(&seen)) agree(s, seen);
    if (timed(s, tUs, out)) s.judge.add({out->peakUs, out->peak, s.waitFresh, s.finder.stoodOut(), false}, (int)threshold);
    PassJudge::Pass told;
    if (!s.judge.next(tUs, s.crossing || s.waits != Seat::Wait::No, &told) || fromBefore(told.us)) return false;
    out->peakUs = told.us;
    out->peak = told.doubt ? told.top | laprf::kDoubt : told.top;
    return true;
}

// Manual's pass that waits, once its whole top has been heard.
bool Detector::timed(Seat& s, uint64_t tUs, laprf::PassFinder::Pass* out) {
    if (s.waits == Seat::Wait::No) return false;
    const uint64_t topUs = s.shape.topUs() > s.waitUs ? s.shape.topUs() : s.waitUs;
    if (s.finder.rose() && tUs - topUs < kAfterTopUs && waiting(s, tUs)) return false;
    handOver(s, out);
    return true;
}

void Detector::handOver(Seat& s, laprf::PassFinder::Pass* out) {
    const bool flutter = s.waits == Seat::Wait::Flutter;
    s.waits = Seat::Wait::No;
    out->peak = s.waitTop;
    out->peakUs = s.waitUs;
    const uint64_t topUs = s.shape.topUs();
    if (!topUs) return;   // no hump yet
    // The hump can be another pass's: the signal hardly rose for this one, or
    // rose again soon after. Then it has its own time. But a flutter over the
    // threshold on the way up or down is no pass, and has the hump's.
    if (!flutter) {
        if ((topUs > s.waitUs ? topUs - s.waitUs : s.waitUs - topUs) > kAfterTopUs) return;
    } else if (topUs < s.waitFromUs && (topUs != s.timedUs || s.waitTop + kAlikeTop >= s.shape.top())) {
        return;
    }
    s.timedUs = topUs;
    // Its top can be another one, long before or after.
    const uint64_t us = s.shape.time();
    if ((us > s.waitUs ? us - s.waitUs : s.waitUs - us) < kWaitUs) {
        out->peakUs = us;
        if (s.shape.top() > out->peak) out->peak = s.shape.top();
    }
}

bool Detector::last(unsigned seat, laprf::PassFinder::Pass* out) {
    if (seat >= kSeats || common_.mode != Mode::Manual) return false;
    Seat& s = seats_[seat];
    if (waiting(s, s.lastUs)) {
        handOver(s, out);
        s.judge.add({out->peakUs, out->peak, s.waitFresh, s.finder.stoodOut(), false}, (int)s.threshold);
    }
    PassJudge::Pass told;
    if (!s.judge.last(&told)) return false;
    out->peakUs = told.us;
    out->peak = told.doubt ? told.top | laprf::kDoubt : told.top;
    return true;
}

bool Detector::sampleManual(Seat& s, uint16_t wire, uint64_t tUs, laprf::PassFinder::Pass* out) {
    // Whole numbers are over a level when they are over its whole part.
    const int start = (int)s.threshold, end = (int)exitFor(s.threshold);
    s.judge.hears(wire > end, tUs);
    if (s.crossing) {
        if (wire > s.top) {
            s.top = wire;
            s.topFirstUs = s.topLastUs = tUs;
        } else if (wire == s.top) {
            s.topLastUs = tUs;
        }
        if (wire > end) return false;
        s.crossing = false;
        s.armed = true;
        out->peakUs = s.topFirstUs + (s.topLastUs - s.topFirstUs) / 2;
        out->peak = s.top;
        return true;
    }
    if (wire <= end) {
        s.armed = true;
    } else if (wire > start) {
        if (s.armed) {
            s.crossing = true;
            s.crossUs = tUs;
            s.fresh = s.judge.arrived();
            s.top = wire;
            s.topFirstUs = s.topLastUs = tUs;
        }
        s.armed = false;
    }
    return false;
}

bool Detector::sampleFinder(Seat& s, uint16_t wire, uint64_t tUs, uint32_t sinceUs, laprf::PassFinder::Pass* out) {
    const bool tuned = common_.mode == Mode::Tuned;
    if (tuned) {
        const Settings& set = settings((unsigned)(&s - seats_));
        s.finder.setRules(set.sens, set.adapt);
        if (s.known && !s.finder.learned()) s.finder.know(s.known);
    }
    s.finder.inRound(round_);
    AutoFinder::Hump hump;
    const bool ended = s.finder.sample(wire, tUs, sinceUs, strongestOther(s, tUs), s.shape, &hump);
    // The fly-through: not a drone held up beside the timer, or carried past.
    if (ended && s.cal == Cal::Fly && hump.quick && !hump.start && hump.us >= s.calStartUs) {
        s.known = (uint16_t)hump.top;
        s.finder.know(s.known);
        s.cal = Cal::Done;
        s.hasCalAt = true;
        s.calAtUs = tUs;
        dirty_ = true;
    }
    AutoFinder::Pass p;
    if (!s.finder.next(&p)) return false;
    if (p.held && fromBefore(p.us)) return false;
    out->peakUs = p.us;
    out->peak = (uint16_t)p.top;
    return true;
}

// The Auto finder saw a pass: whether the mode found exactly one for the lap
// that ended with it. Those it held back come late, and judge none.
void Detector::agree(Seat& s, const AutoFinder::Pass& p) {
    const uint64_t apart = s.foundUs > p.us ? s.foundUs - p.us : p.us - s.foundUs;
    const bool same = s.found && apart <= kSamePassUs;
    if (!p.held) {
        const unsigned before = s.found - (same ? 1 : 0);
        if (before == 1) s.offLaps = 0;
        else if (s.offLaps < kUnsureLaps) ++s.offLaps;
    }
    if (!p.held || same || s.foundUs < p.us) s.found = same ? 1 : 0;   // else it was a later pass's
}

SeatState Detector::stateOf(const Seat& s) const {
    if (!s.sampled) return SeatState::Off;
    if (common_.mode == Mode::Manual) {
        // The noise keeps the signal over a pass's end: none ends, and none counts.
        const bool under = s.hasFloor && s.floor > exitFor(s.threshold);
        return under || s.offLaps >= kUnsureLaps ? SeatState::Unsure : SeatState::Ok;
    }
    if (!s.finder.learned()) return SeatState::Learning;
    return s.finder.lost(s.lastUs) ? SeatState::Unsure : SeatState::Ok;
}

void Detector::stop(unsigned seat, bool armed) {
    if (seat >= kSeats) return;
    // What is left of the pass broken off comes from as far away as it did.
    if (seats_[seat].crossing && seats_[seat].fresh) seats_[seat].judge.brokenOff();
    seats_[seat].crossing = false;
    seats_[seat].armed = armed;
    seats_[seat].finder.stop();
}

void Detector::retuned(unsigned seat) {
    if (seat >= kSeats) return;
    Seat& s = seats_[seat];
    if (s.known) dirty_ = true;
    s.known = 0;
    s.cal = Cal::Idle;
    s.hasCalAt = s.hasFloor = s.sampled = false;
    clear(s);
    s.finder.reset();
    s.shape = Shape();
}

void Detector::serialize(uint8_t* out) const {
    size_t n = 0;
    out[n++] = kStoredVersion;
    out[n++] = (uint8_t)((common_.linked ? 1 : 0) | (uint8_t)common_.mode << 1);
    putSettings(out + n, common_.set);
    n += 3;
    put16(out + n, common_.drop);
    n += 2;
    for (const auto& s : seats_) {
        out[n++] = s.own ? 1 : 0;
        putSettings(out + n, s.set);
        n += 3;
        put16(out + n, s.known);
        n += 2;
    }
    put16(out + n, laprf::crc16Arc(out, n));
}

bool Detector::read(const uint8_t* in, Common* common, Kept (&seats)[kSeats]) {
    if (in[0] != kStoredVersion || in[1] >> 1 > (uint8_t)Mode::Tuned) return false;
    if (get16(in + kStoredSize - 2) != laprf::crc16Arc(in, kStoredSize - 2)) return false;
    common->mode = (Mode)(in[1] >> 1);
    common->linked = in[1] & 1;
    common->drop = get16(in + 5);
    if (!getSettings(in + 2, &common->set) || !validDrop(common->drop)) return false;
    size_t n = 7;
    for (auto& s : seats) {
        if (in[n] > 1 || !getSettings(in + n + 1, &s.set)) return false;
        s.own = in[n];
        s.known = get16(in + n + 4);
        if (s.known > 4095) return false;
        n += 6;
    }
    return true;
}

// Into seats that are new.
bool Detector::restore(const uint8_t* in) {
    Kept kept[kSeats];
    Common common;
    if (!read(in, &common, kept)) return false;
    common_ = common;
    for (unsigned i = 0; i < kSeats; ++i) {
        seats_[i].own = kept[i].own;
        seats_[i].set = kept[i].set;
        seats_[i].known = kept[i].known;
        if (kept[i].known) seats_[i].cal = Cal::Done;
    }
    return true;
}

}  // namespace detect
