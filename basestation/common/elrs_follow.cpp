#include "elrs_follow.h"

#include <string.h>

namespace elrs {

void Follower::start(const Rate& rate, const uint8_t uid[kUidBytes], uint32_t nowUs) {
    *this = Follower();
    rate_ = &rate;
    memcpy(uid_, uid, sizeof uid_);
    keys_ = keysOf(uid);
    hopOrder(keys_.syncWord, hops_);
    slotQ16_ = (uint32_t)rate.slotUs << 16;
    rhythmFromUs_ = nowUs;
}

State Follower::state() const {
    if (state_ == State::Following) return state_;
    if (otherRate_) return State::OtherRate;
    return unmatched_ ? State::Unmatched : state_;
}

int Follower::ppm() const {
    int32_t nominal = (int32_t)rate_->slotUs << 16;
    return (int)((int64_t)((int32_t)slotQ16_ - nominal) * 1000000 / nominal);
}

void Follower::addQ16(int32_t q16) {
    int32_t sum = (int32_t)endFrac_ + (q16 & 0xFFFF);
    endUs_ += (uint32_t)(q16 >> 16) + (uint32_t)(sum >> 16);
    endFrac_ = (uint16_t)sum;
}

void Follower::next() {
    if ((uint8_t)(counter_ + 1) % rate_->slotsPerHop == 0) {
        hop_ = hop_ + 1u < kHops ? (uint8_t)(hop_ + 1) : 0;
        if (!hopHeard_) ++doubt_;
        else doubt_ = doubt_ > kPays ? doubt_ - kPays : 0;
        hopHeard_ = false;
    }
    ++counter_;
    addQ16((int32_t)slotQ16_);
}

void Follower::missed() {
    if (!silent()) {
        ++quiet_;
        if (!onSyncChannel()) ++missing_;
    }
    ++sinceHeard_;
    next();
    if (state_ == State::Following && announced_ && quiet_ >= kQuietSlots) {
        state_ = State::Lost;
        keeping_ = true;
    } else if (state_ == State::Following && doubt_ >= lostHops()) {
        state_ = State::Lost;
        keeping_ = proven_;
        if (proven_) ++counts_.timesLost;
    } else if (sinceHeard_ >= kKeepUs / rate_->slotUs) {
        keeping_ = false;
    }
}

void Follower::tick(uint32_t nowUs) {
    while (clockRuns() && (int32_t)(nowUs - endUs_) > windowUs()) missed();
    if (announced_ && (int32_t)(nowUs - announcedUs_) >= (int32_t)kChangeUs) {
        announced_ = false;
        if (state_ == State::Following) otherRate_ = 0;   // it stayed
    }
    if ((int32_t)(nowUs - rhythmFromUs_) >= (int32_t)kRhythmForUs) {   // a packet's end may be a moment before the last tick
        unmatched_ = pairs_ >= kRhythmPairs;
        pairs_ = 0;
        rhythmFromUs_ = nowUs;
    }
}

// The packet of the slot awaited has come.
void Follower::heard(int32_t errorUs, uint32_t endUs, bool sync) {
    int32_t q16 = errorUs * 65536;
    addQ16(q16 >> kPhaseShift);
    int32_t nominal = (int32_t)rate_->slotUs << 16, most = nominal / 1000000 * (int32_t)kMaxPpm;
    int32_t off = (int32_t)slotQ16_ - nominal + (q16 >> kLengthShift);
    slotQ16_ = (uint32_t)(nominal + (off > most ? most : off < -most ? -most : off));

    if (state_ == State::Following && !fresh_) {
        counts_.expected += missing_;
        uint32_t gap = sinceHeard_ + 1;
        if (gap > kGapSlots) ++counts_.gaps;
        if (gap > counts_.longestGap) counts_.longestGap = gap;
    }
    if (sync) {
        ++counts_.syncs;
    } else if (!onSyncChannel()) {
        ++counts_.expected;
        ++counts_.received;
    }
    if (!onSyncChannel()) proven_ = hopHeard_ = true;
    fresh_ = false;
    state_ = State::Following;
    keeping_ = unmatched_ = anyFailed_ = false;
    pairs_ = 0;
    rhythmFromUs_ = endUs;
    sinceHeard_ = quiet_ = missing_ = 0;
    heardCounter_ = counter_;
    next();
}

// A sync packet's slot as the clock's, and all it says: the transmitter has
// just started, or is new to us. The slot's length stays as learned.
void Follower::adopt(const Sync& s, uint32_t endUs) {
    counter_ = s.counter;
    hop_ = s.hop;
    endUs_ = endUs;
    endFrac_ = 0;
    switches_ = s.switches;
    announced_ = hopHeard_ = false;
    proven_ = fresh_ = true;
    sinceHeard_ = quiet_ = missing_ = 0;
    doubt_ = 0;
}

// Whether what fails comes in a transmitter's rhythm (kRhythmForUs).
void Follower::rhythm(uint32_t endUs) {
    uint32_t since = endUs - failedEndUs_, slot = rate_->slotUs;
    if (anyFailed_ && since < 4 * slot && since > slot / 2) {
        int32_t off = (int32_t)((since + slot / 2) % slot) - (int32_t)(slot / 2);
        if (off >= -kRhythmUs && off <= kRhythmUs && ++pairs_ >= kRhythmPairs) unmatched_ = true;
    }
    anyFailed_ = true;
    failedEndUs_ = endUs;
}

Follower::Heard Follower::packet(const uint8_t bytes[kPacket], uint32_t endUs) {
    uint8_t on = channel();   // where it was heard
    tick(endUs);              // the slots that ended before this one
    int32_t errorUs = (int32_t)(endUs - endUs_);
    bool inSlot = clockRuns() && errorUs >= -earlyUs() && errorUs <= windowUs() && hops_[hop_] == on;

    Sync s;
    if (readSync(bytes, uid_, keys_.checkStart, &s) && hops_[s.hop] == on) {
        bool sameRate = s.rate == rate_->number;
        bool ours = inSlot && s.counter == counter_ && s.hop == hop_;
        otherRate_ = sameRate ? 0 : s.rate;
        if (!sameRate || (ours && s.switches != switches_)) {
            announced_ = true;
            announcedUs_ = endUs;
        }
        // A transmitter that started again has other counters. One about to
        // change its rate is not worth following from here.
        if (!ours) {
            if (!sameRate) return Heard::No;
            adopt(s, endUs);
            errorUs = 0;
        }
        silentEvery_ = s.silentEvery;
        dataHeard_ = false;
        heard(errorUs, endUs, true);
        return Heard::Sync;
    }
    if (inSlot && !silent() && typeOf(bytes) <= kDataPacket && checked(bytes, keys_.checkStart, counter_)) {
        if (state_ != State::Following) {   // found by the kept clock
            proven_ = hopHeard_ = false;
            doubt_ = lostHops() - kProveHops;
            if (!announced_) otherRate_ = 0;
        }
        heard(errorUs, endUs, false);
        if (typeOf(bytes) == kStickPacket) return Heard::Sticks;
        dataHeard_ = true;
        return Heard::Data;
    }
    ++counts_.failed;
    if (state_ != State::Following) rhythm(endUs);
    return Heard::No;
}

}  // namespace elrs
