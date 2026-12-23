#include "sim_frame.h"

#include <string.h>

namespace sim {
namespace {
constexpr uint8_t kHybridBit = 0x40;   // in the last content byte
}

size_t encodeFollow(const Follow& f, uint8_t* out) {
    out[0] = f.id;
    out[1] = f.rate;
    memcpy(out + 2, f.uid, sizeof f.uid);
    return kFollowBytes;
}

bool decodeFollow(const uint8_t* data, size_t n, Follow* out) {
    if (n != kFollowBytes || !data[0]) return false;
    out->id = data[0];
    out->rate = data[1];
    memcpy(out->uid, data + 2, sizeof out->uid);
    return true;
}

size_t encodeSpeed(uint32_t baud, uint8_t* out) {
    for (unsigned b = 0; b < kSpeedBytes; ++b) out[b] = (uint8_t)(baud >> (8 * b));
    return kSpeedBytes;
}

bool decodeSpeed(const uint8_t* data, size_t n, uint32_t* out) {
    if (n != kSpeedBytes) return false;
    uint32_t baud = 0;
    for (unsigned b = 0; b < kSpeedBytes; ++b) baud |= (uint32_t)data[b] << (8 * b);
    for (uint32_t s : kSpeeds)
        if (s == baud) {
            *out = baud;
            return true;
        }
    return false;
}

size_t encodeSticks(const Sticks& s, uint8_t* out) {
    memcpy(out, s.content, sizeof s.content);
    out[5] = (uint8_t)((out[5] & ~kHybridBit) | (s.switches ? kHybridBit : 0));
    out[6] = s.counter;
    out[7] = (uint8_t)(s.heldUs / kHeldStepUs < 255 ? s.heldUs / kHeldStepUs : 255);
    return kSticksBytes;
}

bool decodeSticks(const uint8_t* data, size_t n, Sticks* out) {
    if (n != kSticksBytes) return false;
    memcpy(out->content, data, sizeof out->content);
    out->switches = data[5] & kHybridBit ? 1 : 0;
    out->content[5] &= (uint8_t)~kHybridBit;
    out->counter = data[6];
    out->heldUs = data[7] * kHeldStepUs;
    return true;
}

size_t encodeStatus(const Status& s, uint8_t* out) {
    const elrs::Counts& c = s.counts;
    const uint8_t head[8] = {s.id, (uint8_t)s.radio, (uint8_t)s.state, s.otherRate, s.switches, s.silentEvery,
                             (uint8_t)s.ppm, (uint8_t)(s.ppm >> 8)};
    memcpy(out, head, sizeof head);
    const uint32_t counts[7] = {c.expected, c.received, c.gaps, c.longestGap, c.timesLost, c.syncs, c.failed};
    for (unsigned i = 0; i < 7; ++i)
        for (unsigned b = 0; b < 4; ++b) out[8 + 4 * i + b] = (uint8_t)(counts[i] >> (8 * b));
    return kStatusBytes;
}

bool decodeStatus(const uint8_t* data, size_t n, Status* out) {
    if (n != kStatusBytes || data[1] > (uint8_t)Radio::Dead || data[2] > (uint8_t)elrs::State::OtherRate) return false;
    out->id = data[0];
    out->radio = (Radio)data[1];
    out->state = (elrs::State)data[2];
    out->otherRate = data[3];
    out->switches = data[4];
    out->silentEvery = data[5];
    out->ppm = (int16_t)(data[6] | data[7] << 8);
    elrs::Counts& c = out->counts;
    uint32_t* const counts[7] = {&c.expected, &c.received, &c.gaps, &c.longestGap, &c.timesLost, &c.syncs, &c.failed};
    for (unsigned i = 0; i < 7; ++i) {
        *counts[i] = 0;
        for (unsigned b = 0; b < 4; ++b) *counts[i] |= (uint32_t)data[8 + 4 * i + b] << (8 * b);
    }
    return true;
}

}  // namespace sim
