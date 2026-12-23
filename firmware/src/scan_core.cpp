#include "scan_core.h"

#include <math.h>

namespace scan {

const char* stateName(State s) {
    switch (s) {
        case State::Scan: return "scanning";
        case State::ErrRf: return "RADIO FAULT";
        case State::Idle:
        default: return "idle (no frequency)";
    }
}

Core::Core(RadioPort& radio, int gain, bool radioOk)
    : radio_(radio), gain_(gain), state_(radioOk ? State::Idle : State::ErrRf) {}

bool Core::setFrequencies(const uint16_t* mhz) {
    uint8_t mask = 0;
    for (int i = 0; i < kSlots; ++i) {
        if (!mhz[i]) continue;
        if (mhz[i] < kMinMhz || mhz[i] > kMaxMhz) return false;
        mask |= (uint8_t)(1u << i);
    }
    for (int i = 0; i < kSlots; ++i) {
        if (mhz_[i] != mhz[i]) filt_[i].reset();
        mhz_[i] = mhz[i];
    }
    mask_ = mask;
    failRun_ = 0;
    if (state_ == State::ErrRf) recheckNow_ = true;
    else state_ = mask_ ? State::Scan : State::Idle;
    return true;
}

void Core::recheck(uint32_t nowUs) {
    if (state_ != State::ErrRf) return;
    if (!rechecked_ && !recheckNow_) {   // the fault is new: the first check a while from now
        rechecked_ = true;
        recheckedUs_ = nowUs;
        return;
    }
    if (!recheckNow_ && nowUs - recheckedUs_ < kRecheckUs) return;
    recheckNow_ = false;
    rechecked_ = true;
    recheckedUs_ = nowUs;
    if (!radio_.check()) return;
    rechecked_ = false;
    failRun_ = 0;
    for (auto& f : filt_) f.reset();
    state_ = mask_ ? State::Scan : State::Idle;
}

void Core::cycle(uint32_t nowUs) {
    recheck(nowUs);
    if (state_ != State::Scan || (begun_ && nowUs - roundUs_ < kRoundUs)) return;
    begun_ = true;
    roundUs_ = nowUs;
    for (int i = 0; i < kSlots; ++i) {
        if (!(mask_ & (1u << i))) continue;
        radio_.hop(mhz_[i], slotGain(i));
        float db = 0;
        uint32_t t = nowUs;
        if (!radio_.measure(&db, &t)) {
            ++failedDumps;
            if (++failRun_ >= kFailsForErrRf) {
                state_ = State::ErrRf;
                return;
            }
            continue;
        }
        failRun_ = 0;
        const uint16_t value = rssiFromDb(filt_[i].push(db, kAlpha));
        ++samples;
        if (onSample) onSample((unsigned)i, value, t);
    }
    ++cycles;
}

bool Core::probe(int slot, uint16_t* rssi) {
    if (state_ != State::Scan || slot < 0 || slot >= kSlots || !(mask_ & (1u << slot))) return false;
    radio_.hop(mhz_[slot], slotGain(slot));
    float db = 0;
    uint32_t t = 0;
    if (!radio_.measure(&db, &t)) {
        ++failedDumps;
        return false;
    }
    *rssi = rssiFromDb(db);
    return true;
}

bool Core::measureAt(uint16_t mhz, float* db) {
    if (state_ == State::ErrRf || mhz < kMinMhz || mhz > kMaxMhz) return false;
    radio_.hop(mhz, gain_);
    uint32_t t = 0;
    if (radio_.measure(db, &t)) return true;
    ++failedDumps;
    return false;
}

void Core::setSlotGain(int slot, int gain) {
    if (slot < 0 || slot >= kSlots) return;
    if (gain < 0 || gain > radio_.gainMax()) gain = -1;
    if (slotGain_[slot] == gain) return;
    slotGain_[slot] = (int16_t)gain;
    filt_[slot].reset();   // readings at the old gain would smear into the new
}

int Core::slotGain(int slot) const {
    if (slot < 0 || slot >= kSlots || slotGain_[slot] < 0) return gain_;
    return slotGain_[slot];
}

uint16_t Core::rssiFromDb(float db) {
    float v = (db - kDbLo) * 1023.0f / (kDbHi - kDbLo);
    if (!(v > 0)) return 0;   // also catches NaN
    if (v > 1023) return 1023;
    return (uint16_t)lroundf(v);
}

}  // namespace scan
