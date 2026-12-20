#include "gate_link.h"

#include <string.h>

namespace gate {
namespace {

constexpr size_t kCommon = 6;
constexpr size_t kPassBytes = 9;
constexpr size_t kStatusBytes = kCommon + 11 + kSeats + 3;
constexpr size_t kSumStatusBytes = kCommon + 11 + kSeats + 1;   // before the poll's SNR and count
constexpr size_t kLevelsStatusBytes = kCommon + 11 + kSeats;    // before seatsSum
constexpr size_t kOldStatusBytes = kCommon + 11;               // before the levels
constexpr size_t kSlotBytes = 4;
static_assert(kCommon + 1 + kPassesPerReply * kPassBytes <= lorapkt::kMaxBody, "passes fit one packet");
static_assert(kCommon + 1 + kSlotsPerReply * kSlotBytes <= lorapkt::kMaxBody, "slots fit one packet");
static_assert(kStatusBytes <= lorapkt::kMaxBody, "status fits one packet");
static_assert(kSeats % kSlotsPerReply == 0, "whole slot pages");

struct Out {
    uint8_t* p;
    size_t n = 0;
    void u8(uint8_t v) { p[n++] = v; }
    void u16(uint16_t v) { u8((uint8_t)v), u8((uint8_t)(v >> 8)); }
    void u32(uint32_t v) { u16((uint16_t)v), u16((uint16_t)(v >> 16)); }
};

struct In {
    const uint8_t* p;
    size_t n = 0;
    uint8_t u8() { return p[n++]; }
    uint16_t u16() {
        uint16_t lo = u8();
        return (uint16_t)(lo | (u8() << 8));
    }
    uint32_t u32() {
        uint32_t lo = u16();
        return lo | ((uint32_t)u16() << 16);
    }
};

}  // namespace

size_t encodePoll(const Poll& p, uint16_t seq, uint8_t* out, size_t cap) {
    if (p.argLen > kMaxArgs) return 0;
    uint8_t body[lorapkt::kMaxBody];
    Out o{body};
    o.u16(p.net);
    o.u16(p.boot);
    o.u16(p.ack);
    o.u8(p.cmdSeq);
    o.u8(p.cmd);
    memcpy(body + o.n, p.args, p.argLen);
    return lorapkt::encode(lorapkt::kTypeGatePoll, seq, body, o.n + p.argLen, out, cap);
}

bool decodePoll(const lorapkt::Packet& in, Poll& out) {
    if (in.type != lorapkt::kTypeGatePoll || in.len < 8) return false;
    In i{in.body};
    out = Poll();
    out.net = i.u16();
    out.boot = i.u16();
    out.ack = i.u16();
    out.cmdSeq = i.u8();
    out.cmd = i.u8();
    out.argLen = (uint8_t)(in.len - 8);
    memcpy(out.args, in.body + 8, out.argLen);
    return out.net != 0;
}

bool decodeReply(const lorapkt::Packet& in, Reply& out) {
    out = Reply();
    if (in.len < kCommon) return false;
    In i{in.body};
    out.type = in.type;
    out.net = i.u16();
    out.boot = i.u16();
    out.cmdAck = i.u8();
    out.race = i.u8();
    switch (in.type) {
    case lorapkt::kTypeGateStatus:
        if (in.len != kStatusBytes && in.len != kSumStatusBytes && in.len != kLevelsStatusBytes &&
            in.len != kOldStatusBytes)
            return false;
        out.nowMs = i.u32();
        out.raceStartMs = i.u32();
        out.seatsOn = i.u8();
        out.pollRssi = (int8_t)i.u8();
        out.waiting = i.u8();
        out.haveLevels = in.len >= kLevelsStatusBytes;
        for (unsigned k = 0; out.haveLevels && k < kSeats; ++k) out.levels[k] = (uint16_t)(i.u8() << 4);
        if (in.len >= kSumStatusBytes) out.seatsSum = i.u8();
        out.havePollLink = in.len == kStatusBytes;
        if (out.havePollLink) {
            out.pollSnrQ = (int8_t)i.u8();
            out.pollsHeard = i.u8();
        }
        return true;
    case lorapkt::kTypeGateIdle:
        return in.len == kCommon;
    case lorapkt::kTypeGatePasses:
    case lorapkt::kTypeGatePush:
        out.count = i.u8();
        if (out.count > kPassesPerReply || in.len != kCommon + 1 + out.count * kPassBytes) return false;
        for (unsigned k = 0; k < out.count; ++k) {
            Pass& p = out.passes[k];
            p.id = i.u16();
            p.seat = i.u8();
            p.ms = i.u32();
            p.peak = i.u16();
        }
        return true;
    case lorapkt::kTypeGateSlots:
        if (in.len != kCommon + 1 + kSlotsPerReply * kSlotBytes) return false;
        out.first = i.u8();
        if (out.first % kSlotsPerReply || out.first >= kSeats) return false;
        for (unsigned k = 0; k < kSlotsPerReply; ++k) {
            uint16_t f = i.u16();
            out.slots[k].on = f & 0x8000;
            out.slots[k].mhz = f & 0x7FFF;
            out.slots[k].threshold = i.u16();
        }
        return true;
    default:
        return false;
    }
}

uint8_t seatsSum(const Slot (&slots)[kSeats]) {
    // CRC-8 (polynomial 0x07) over each seat as sent in kTypeSlots.
    uint8_t c = 0;
    auto add = [&c](uint8_t b) {
        c ^= b;
        for (int k = 0; k < 8; ++k) c = (uint8_t)(c & 0x80 ? (c << 1) ^ 0x07 : c << 1);
    };
    for (const Slot& sl : slots) {
        uint16_t f = (uint16_t)((sl.mhz & 0x7FFF) | (sl.on ? 0x8000 : 0));
        add((uint8_t)f), add((uint8_t)(f >> 8));
        add((uint8_t)sl.threshold), add((uint8_t)(sl.threshold >> 8));
    }
    return c ? c : 1;
}

bool setSlotArgs(const Poll& p, SetSlot& out) {
    if (p.cmd != kCmdSetSlot || p.argLen != 7) return false;
    In i{p.args};
    out.seat = i.u8();
    out.on = i.u8() != 0;
    out.mhz = i.u16();
    out.threshold = i.u16();
    uint8_t g = i.u8();
    out.gain = g == 255 ? -1 : g;
    if (out.seat >= kSeats || out.threshold > 4096 || (out.gain > 89)) return false;
    return !out.on || (out.mhz >= 5180 && out.mhz <= 5917);
}

bool raceStartDelay(const Poll& p, uint16_t* ms) {
    if (p.cmd != kCmdRaceStart || p.argLen != 2) return false;
    *ms = (uint16_t)(p.args[0] | (p.args[1] << 8));
    return true;
}

void Station::addPass(uint8_t seat, uint32_t ms, uint16_t peak) {
    if (waiting() == kKept) {
        ++first_;
        ++dropped_;
    }
    Pass& p = kept_[next_ % kKept];
    p.id = next_++;
    p.seat = seat;
    p.ms = ms;
    p.peak = peak;
}

bool Station::accept(const Poll& p) {
    if (p.boot == boot_) {
        // The ack confirms every pass up to it; one outside the passes held
        // (from before a drop, or garbage) confirms nothing.
        uint16_t confirmed = (uint16_t)(p.ack + 1 - first_);
        if (confirmed <= waiting()) first_ = (uint16_t)(first_ + confirmed);
    }
    return p.cmd != kCmdNone && p.cmdSeq != 0 && p.cmdSeq != cmdAck_;
}

size_t Station::reply(const Poll& p, const State& s, uint16_t seq, uint8_t* out, size_t cap) {
    uint8_t body[lorapkt::kMaxBody];
    Out o{body};
    o.u16(net_);
    o.u16(boot_);
    o.u8(cmdAck_);
    o.u8(s.race);
    uint8_t type;
    uint8_t first = 0;
    uint8_t sum = s.slotsCurrent ? seatsSum(s.slots) : 0;
    Said now;
    now.race = s.race;
    now.seatsOn = s.seatsOn;
    now.seatsSum = sum;
    now.raceStartMs = s.raceStartMs;
    if (now != said_) statusLeft_ = 2;   // twice, in case one is lost
    said_ = now;
    if (p.cmd == kCmdGetSlots && s.slotsCurrent && p.argLen == 1 && p.args[0] % kSlotsPerReply == 0 &&
        (first = p.args[0]) < kSeats) {
        type = lorapkt::kTypeGateSlots;
        o.u8(first);
        for (unsigned k = 0; k < kSlotsPerReply; ++k) {
            const Slot& sl = s.slots[first + k];
            o.u16((uint16_t)((sl.mhz & 0x7FFF) | (sl.on ? 0x8000 : 0)));
            o.u16(sl.threshold);
        }
    } else if (waiting()) {
        type = lorapkt::kTypeGatePasses;
        unsigned n = waiting() < kPassesPerReply ? waiting() : kPassesPerReply;
        o.u8((uint8_t)n);
        for (unsigned k = 0; k < n; ++k) {
            const Pass& ps = kept_[(uint16_t)(first_ + k) % kKept];
            o.u16(ps.id);
            o.u8(ps.seat);
            o.u32(ps.ms);
            o.u16(ps.peak);
        }
        uint16_t last = (uint16_t)(first_ + n - 1);
        if ((int16_t)(last - pushed_) > 0) pushed_ = last;   // sent: no push for these
    } else if (statusLeft_ || ++sinceStatus_ >= kStatusEvery) {
        if (statusLeft_) --statusLeft_;
        sinceStatus_ = 0;
        type = lorapkt::kTypeGateStatus;
        o.u32(s.nowMs);
        o.u32(s.raceStartMs);
        o.u8(s.seatsOn);
        o.u8((uint8_t)s.pollRssi);
        o.u8((uint8_t)waiting());
        for (unsigned k = 0; k < kSeats; ++k) o.u8((uint8_t)(s.levels[k] > 4095 ? 255 : s.levels[k] >> 4));
        o.u8(sum);
        o.u8((uint8_t)s.pollSnrQ);
        o.u8(s.pollsHeard);
    } else {
        type = lorapkt::kTypeGateIdle;
    }
    return lorapkt::encode(type, seq, body, o.n, out, cap);
}

void Station::polled(uint32_t nowMs) {
    if (polled_) pollGapMs_ = nowMs - lastPollMs_;
    lastPollMs_ = nowMs;
    polled_ = true;
}

unsigned Station::unpushed() const {
    int16_t ahead = (int16_t)(next_ - 1 - pushed_);   // pushed_ may be older than the passes held
    unsigned n = ahead > 0 ? (unsigned)ahead : 0;
    return n < waiting() ? n : waiting();
}

size_t Station::pushBytes() const {
    unsigned n = unpushed();
    if (!n) return 0;
    if (n > kPassesPerReply) n = kPassesPerReply;
    return lorapkt::kHeader + kCommon + 1 + n * kPassBytes;
}

bool Station::pushFits(uint32_t nowMs, uint32_t airMs) const {
    if (!polled_) return false;   // no base station heard: nobody to push to
    uint32_t since = nowMs - lastPollMs_;
    if (since > kPushQuietMs) return false;
    if (!pollGapMs_) return true;
    // Done before the next poll is due, with room for its timing to vary, or
    // the base station has gone quiet for two polls' time.
    return since + airMs + kPushGuardMs <= pollGapMs_ || since >= 2 * pollGapMs_;
}

size_t Station::push(uint8_t race, uint16_t seq, uint8_t* out, size_t cap) {
    unsigned n = unpushed();
    if (!n) return 0;
    if (n > kPassesPerReply) n = kPassesPerReply;
    uint8_t body[lorapkt::kMaxBody];
    Out o{body};
    o.u16(net_);
    o.u16(boot_);
    o.u8(cmdAck_);
    o.u8(race);
    o.u8((uint8_t)n);
    uint16_t from = (uint16_t)(next_ - unpushed());
    for (unsigned k = 0; k < n; ++k) {
        const Pass& ps = kept_[(uint16_t)(from + k) % kKept];
        o.u16(ps.id);
        o.u8(ps.seat);
        o.u32(ps.ms);
        o.u16(ps.peak);
    }
    size_t len = lorapkt::encode(lorapkt::kTypeGatePush, seq, body, o.n, out, cap);
    if (len) pushed_ = (uint16_t)(from + n - 1);
    return len;
}

}  // namespace gate
