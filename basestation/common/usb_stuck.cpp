#include "usb_stuck.h"

namespace usbStuck {

namespace {
constexpr uint32_t kEnabled = 1u << 31;   // DIEPCTL.EPENA
uint32_t bytesLeft(uint32_t tsiz) { return tsiz & 0x7FFFFu; }
uint32_t packetsLeft(uint32_t tsiz) { return (tsiz >> 19) & 0x3FFu; }
}  // namespace

State classify(const InEndpoint& e) {
    if (!(e.ctl & kEnabled)) return State::Ok;
    if (bytesLeft(e.tsiz) && !e.refillOn) return State::NoRefill;
    if (!bytesLeft(e.tsiz) && packetsLeft(e.tsiz) && e.fifoFree >= e.fifoDepth) return State::Lost;
    return State::Ok;
}

State Watch::check(const InEndpoint& e) {
    State s = classify(e);
    if (s != State::Lost) {
        lostTsiz_ = 0;
        return s;
    }
    if (lostTsiz_ == e.tsiz) return State::Lost;
    lostTsiz_ = e.tsiz;
    return State::Ok;
}

bool Silence::check(uint32_t nowMs, uint32_t sent, uint32_t givenUp, uint32_t heard) {
    if (sent != sent_ || givenUp == givenUp_) {   // one got out, or none has been given up since
        sent_ = sent, givenUp_ = givenUp, heard_ = heard, sinceMs_ = nowMs;
        return false;
    }
    return sent >= kSentBefore && nowMs - sinceMs_ >= kSilentMs && givenUp - givenUp_ >= kSilentGivenUp &&
           heard - heard_ >= kSilentHeard;
}

}  // namespace usbStuck
