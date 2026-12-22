#include "gate_link.h"

#include <string.h>

#include "power_logic.h"
#include "saving_logic.h"

namespace gate {
namespace {

constexpr size_t kCommon = 6;
constexpr size_t kPassBytes = 9;
constexpr size_t kPowerBytes = 8;
constexpr size_t kGpsBytes = 2;
constexpr size_t kRaceStatusBytes = 7;   // raceSum, UTC seconds (4) and milliseconds (2)
constexpr size_t kBatPctBytes = 1;
constexpr size_t kRefusedBytes = 3;   // the refused command's number, why, health
constexpr uint8_t kReceiverKnown = 0x01, kReceiverStopped = 0x02, kResting = 0x04, kOlderKept = 0x08, kUtcNtp = 0x10;   // health
constexpr size_t kStatusBody =
    kCommon + 11 + kSeats + 3 + kPowerBytes + kGpsBytes + kSavingArgs + kRaceStatusBytes + kBatPctBytes +
    kRefusedBytes;
static_assert(lorapkt::kHeader + kStatusBody == gate::kStatusBytes, "the status as the header says");
constexpr size_t kBatPctStatusBytes = kStatusBody - kRefusedBytes;      // before the refused command
constexpr size_t kRaceStatusEnd = kBatPctStatusBytes - kBatPctBytes;    // before the battery percent
constexpr size_t kSavingStatusBytes = kRaceStatusEnd - kRaceStatusBytes;   // before the race part
constexpr size_t kPowerStatusBytes = kSavingStatusBytes - kSavingArgs;   // before the power saving settings
constexpr size_t kPollLinkStatusBytes = kCommon + 11 + kSeats + 3;    // before the power
constexpr size_t kSumStatusBytes = kCommon + 11 + kSeats + 1;   // before the poll's SNR and count
constexpr size_t kLevelsStatusBytes = kCommon + 11 + kSeats;    // before seatsSum
constexpr size_t kOldStatusBytes = kCommon + 11;               // before the levels
constexpr size_t kSlotBytes = 4;
constexpr size_t kRoundBytes = 15;
constexpr size_t kRaceHeaderBody = kCommon + 1 + 2 + kRaceFormatArgs + 4 + 1;
constexpr size_t kRoundsBody = kCommon + 2 + kRoundsPerReply * kRoundBytes;
static_assert(lorapkt::kHeader + kRaceHeaderBody <= kLongestReply && lorapkt::kHeader + kRoundsBody <= kLongestReply,
              "race replies within kLongestReply");
static_assert(racelogic::kRounds <= 255, "round indexes fit a byte");
static_assert(kCommon + 1 + kPassesPerReply * kPassBytes <= lorapkt::kMaxBody, "passes fit one packet");
static_assert(kCommon + 1 + kSlotsPerReply * kSlotBytes <= lorapkt::kMaxBody, "slots fit one packet");
static_assert(kStatusBody <= lorapkt::kMaxBody, "status fits one packet");
static_assert(lorapkt::kHeader + kCommon + 1 + kPassesPerReply * kPassBytes <= kLongestReply &&
                  lorapkt::kHeader + kStatusBody <= kLongestReply &&
                  lorapkt::kHeader + kCommon + ota::kInfoBytes <= kLongestReply,
              "every reply within kLongestReply");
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

uint8_t clampU8(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

void writePower(Out& o, const hw::Power& p) {
    o.u8(p.batMv.known ? clampU8((p.batMv.value + 10) / 20) : 0);
    o.u8((uint8_t)((uint8_t)p.source | (uint8_t)p.charge << 2 | (p.low ? 0x20 : 0) | (p.turningOff ? 0x40 : 0) |
                   (p.settings.charge ? 0x80 : 0)));
    bool read = p.charge != hw::Charge::Unknown;
    o.u8(read && p.chargeMa.known ? clampU8((p.chargeMa.value + 25) / 50) : 0);
    o.u8(read && p.faults.known ? clampU8(p.faults.value) : 0);
    o.u8(clampU8(p.settings.maxMa / 64));
    o.u8(clampU8((p.settings.fullMv - 3840) / 16));
    float t = p.tempC.known ? p.tempC.value : -128.0f;
    o.u8((uint8_t)(int8_t)(t <= -127.5f ? -128 : t >= 127.0f ? 127 : (int)(t < 0 ? t - 0.5f : t + 0.5f)));
    o.u8((uint8_t)((p.cold ? 1 : 0) | (p.battery.known ? (p.battery.value ? 4 : 2) : 0) | (p.hot ? 8 : 0) |
                   (p.throttled ? 16 : 0)));
}

void readPower(In& i, hw::Power& p) {
    p = hw::Power();
    uint8_t bat = i.u8(), flags = i.u8(), charge = i.u8(), faults = i.u8(), maxMa = i.u8(), full = i.u8();
    int8_t temp = (int8_t)i.u8();
    uint8_t more = i.u8();
    if (temp != -128) p.tempC.set(temp);
    p.cold = more & 1;
    p.hot = more & 8;
    p.throttled = more & 16;
    if ((more >> 1 & 3) == 1) p.battery.set(false);
    if ((more >> 1 & 3) == 2) p.battery.set(true);
    if (bat) {
        p.batMv.set(bat * 20);
        p.batPct.set(powerlogic::percent(bat * 20));
    }
    p.source = (hw::Source)(flags & 3);
    uint8_t state = (flags >> 2) & 7;
    p.charge = state <= (uint8_t)hw::Charge::Done ? (hw::Charge)state : hw::Charge::Unknown;
    p.low = flags & 0x20;
    p.turningOff = flags & 0x40;
    p.settings.charge = flags & 0x80;
    if (p.charge != hw::Charge::Unknown) {
        p.chargeMa.set(charge * 50);
        p.faults.set(faults);
    }
    p.settings.maxMa = (uint16_t)(maxMa * 64);
    p.settings.fullMv = (uint16_t)(3840 + full * 16);
}

// The power saving settings, the same in kCmdSaving and in the status.
constexpr uint8_t kSavingRest = 0x01, kSavingEthOff = 0x02, kSavingGpsSleep = 0x04;

void writeSaving(Out& o, const hw::SavingSettings& s) {
    o.u8((uint8_t)((s.rest ? kSavingRest : 0) | (s.ethOff ? kSavingEthOff : 0) | (s.gpsSleep ? kSavingGpsSleep : 0)));
    o.u8((uint8_t)(s.restMin > 255 ? 255 : s.restMin));
    o.u8(s.looksPerS);
}

// False for an unknown flag or a value out of range (saving::valid).
bool readSaving(In& i, hw::SavingSettings& s) {
    uint8_t flags = i.u8();
    s.rest = flags & kSavingRest;
    s.ethOff = flags & kSavingEthOff;
    s.gpsSleep = flags & kSavingGpsSleep;
    s.restMin = i.u8();
    s.looksPerS = i.u8();
    return !(flags & ~(kSavingRest | kSavingEthOff | kSavingGpsSleep)) && saving::valid(s);
}

void writeFormat(Out& o, const racelogic::Format& f) {
    o.u8((uint8_t)((f.endBy == racelogic::EndBy::Time ? 1 : 0) | (f.holeshot ? 2 : 0) | ((uint8_t)f.rank & 3) << 2));
    o.u8(f.laps);
    o.u8(f.mins);
    o.u16(f.autoS);
    o.u8(f.delayMinS);
    o.u8(f.delayMaxS);
    o.u16(f.minLapDs);
}

// False for an unknown flag or a value out of range (racelogic::valid).
bool readFormat(In& i, racelogic::Format& f) {
    uint8_t flags = i.u8();
    f.endBy = flags & 1 ? racelogic::EndBy::Time : racelogic::EndBy::Laps;
    f.holeshot = flags & 2;
    f.rank = (racelogic::Rank)(flags >> 2 & 3);
    f.laps = i.u8();
    f.mins = i.u8();
    f.autoS = i.u16();
    f.delayMinS = i.u8();
    f.delayMaxS = i.u8();
    f.minLapDs = i.u16();
    return !(flags & ~0x0F) && racelogic::valid(f);
}

void writeRound(Out& o, const racelogic::Round& r) {
    o.u16(r.n);
    o.u8((uint8_t)((r.final ? 1 : 0) | (r.endBy == racelogic::EndBy::Time ? 2 : 0) | (r.holeshot ? 4 : 0)));
    o.u8(r.laps);
    o.u8(r.mins);
    o.u16(r.minLapDs);
    o.u32(r.startMs);
    o.u32(r.endMs);
}

void readRound(In& i, racelogic::Round& r) {
    r.n = i.u16();
    uint8_t flags = i.u8();
    r.final = flags & 1;
    r.endBy = flags & 2 ? racelogic::EndBy::Time : racelogic::EndBy::Laps;
    r.holeshot = flags & 4;
    r.laps = i.u8();
    r.mins = i.u8();
    r.minLapDs = i.u16();
    r.startMs = i.u32();
    r.endMs = i.u32();
}

void writeGps(Out& o, const hw::GpsBrief& g) {
    int sats = g.sats.known ? (g.sats.value > 31 ? 31 : g.sats.value < 0 ? 0 : g.sats.value) : 0;
    o.u8((uint8_t)(sats | (g.fix ? 0x20 : 0) | (uint8_t)g.receiver << 6));
    o.u8(g.inView.known ? (uint8_t)(g.inView.value > 254 ? 254 : g.inView.value < 0 ? 0 : g.inView.value) : 255);
}

void readGps(In& i, hw::GpsBrief& g) {
    g = hw::GpsBrief();
    uint8_t a = i.u8(), v = i.u8();
    g.receiver = (hw::GpsReceiver)(a >> 6);
    g.fix = a & 0x20;
    if (g.receiver != hw::GpsReceiver::Unknown) g.sats.set(a & 0x1F);
    if (v != 255) g.inView.set(v);
}

}  // namespace

const char* refusalText(Refusal r) {
    switch (r) {
    case Refusal::None: break;
    case Refusal::Unknown: return "its firmware does not know the command";
    case Refusal::BadArgs: return "a value is out of range";
    case Refusal::RoundOn: return "a round is staged or runs";
    case Refusal::LapRFRace: return "LiveTime runs a race";
    case Refusal::NotOnBattery: return "it is not on battery";
    case Refusal::Updating: return "its firmware is being updated";
    case Refusal::PassesWaiting: return "it has passes the base station does not have yet";
    case Refusal::Failed: return "it did not work, try again";
    case Refusal::AnotherRound: return "another round has started since";
    }
    return "for a reason this base station does not know";
}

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
        if (in.len < kStatusBody && in.len != kBatPctStatusBytes && in.len != kRaceStatusEnd && in.len != kSavingStatusBytes &&
            in.len != kPowerStatusBytes &&
            in.len != kPollLinkStatusBytes &&
            in.len != kSumStatusBytes &&
            in.len != kLevelsStatusBytes && in.len != kOldStatusBytes)
            return false;
        out.nowMs = i.u32();
        out.raceStartMs = i.u32();
        out.seatsOn = i.u8();
        out.pollRssi = (int8_t)i.u8();
        out.waiting = i.u8();
        out.haveLevels = in.len >= kLevelsStatusBytes;
        for (unsigned k = 0; out.haveLevels && k < kSeats; ++k) out.levels[k] = (uint16_t)(i.u8() << 4);
        if (in.len >= kSumStatusBytes) out.seatsSum = i.u8();
        out.havePollLink = in.len >= kPollLinkStatusBytes;
        if (out.havePollLink) {
            out.pollSnrQ = (int8_t)i.u8();
            out.pollsHeard = i.u8();
        }
        out.havePower = in.len >= kPowerStatusBytes;
        if (out.havePower) readPower(i, out.power), readGps(i, out.gps);
        if (in.len >= kSavingStatusBytes) out.haveSaving = readSaving(i, out.saving);
        out.haveRace = in.len >= kRaceStatusEnd;
        if (out.haveRace) {
            out.raceSum = i.u8();
            uint32_t s = i.u32();
            uint16_t ms = i.u16();
            out.utcMs = (uint64_t)s * 1000 + ms;
        }
        if (in.len >= kBatPctStatusBytes) {   // the timer's own estimate (powerlogic::BatteryGauge)
            uint8_t pct = i.u8();
            out.power.batPct = hw::Opt<int>();
            if (pct <= 100 && out.power.batMv.known) out.power.batPct.set(pct);
        }
        out.haveRefused = in.len >= kStatusBody;   // trailing bytes from newer timers are ignored
        if (out.haveRefused) {
            out.refusedSeq = i.u8();
            out.refused = (Refusal)i.u8();
            uint8_t health = i.u8();
            if (health & kReceiverKnown) out.receiverStopped.set(health & kReceiverStopped);
            out.resting = health & kResting;
            out.olderKept = health & kOlderKept;
            out.utcNtp = health & kUtcNtp;
        }
        return true;
    case lorapkt::kTypeGateRace:
        if (in.len < kCommon + 2) return false;
        out.first = i.u8();
        if (out.first == kRaceHeader) {
            if (in.len != kRaceHeaderBody) return false;
            out.session = i.u8();
            uint8_t st = i.u8();
            if (st > (uint8_t)racelogic::State::Waiting) return false;
            out.raceState = (racelogic::State)st;
            if (!readFormat(i, out.format)) return false;
            out.nextMs = i.u32();
            out.roundCount = i.u8();
            return out.roundCount <= racelogic::kRounds;
        }
        out.count = i.u8();
        if (out.count > kRoundsPerReply || in.len != kCommon + 2 + out.count * kRoundBytes ||
            out.first + out.count > racelogic::kRounds)
            return false;
        for (unsigned k = 0; k < out.count; ++k) readRound(i, out.rounds[k]);
        return true;
    case lorapkt::kTypeGateIdle:
        return in.len == kCommon;
    case lorapkt::kTypeGateOta:
        return ota::decodeInfo(in.body + kCommon, in.len - kCommon, out.ota);
    case lorapkt::kTypeGatePasses:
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

void powerArgs(const hw::PowerSettings& s, uint8_t (&out)[kPowerArgs]) {
    Out o{out};
    o.u8(s.charge ? 1 : 0);
    o.u16(s.maxMa);
    o.u16(s.fullMv);
}

bool powerArgs(const Poll& p, hw::PowerSettings& out) {
    if (p.cmd != kCmdPower || p.argLen != kPowerArgs || p.args[0] > 1) return false;
    In i{p.args};
    out.charge = i.u8() != 0;
    out.maxMa = i.u16();
    out.fullMv = i.u16();
    return powerlogic::valid(out);
}

void savingArgs(const hw::SavingSettings& s, uint8_t (&out)[kSavingArgs]) {
    Out o{out};
    writeSaving(o, s);
}

bool savingArgs(const Poll& p, hw::SavingSettings& out) {
    if (p.cmd != kCmdSaving || p.argLen != kSavingArgs) return false;
    In i{p.args};
    return readSaving(i, out);
}

bool raceStartDelay(const Poll& p, uint16_t* ms) {
    if (p.cmd != kCmdRaceStart || (p.argLen != 2 && p.argLen != 3)) return false;
    if (p.argLen == 3 && (p.args[2] < 1 || p.args[2] > 50)) return false;
    *ms = (uint16_t)(p.args[0] | (p.args[1] << 8));
    return true;
}

uint8_t raceStartFinalLaps(const Poll& p) { return p.cmd == kCmdRaceStart && p.argLen == 3 ? p.args[2] : 0; }

bool raceStopStart(const Poll& p, uint32_t* startMs) {
    if (p.cmd != kCmdRaceStop || p.argLen != 4) return false;
    In i{p.args};
    *startMs = i.u32();
    return true;
}

void raceFormatArgs(const racelogic::Format& f, uint8_t (&out)[kRaceFormatArgs]) {
    Out o{out};
    writeFormat(o, f);
}

bool raceFormatArgs(const Poll& p, racelogic::Format& out) {
    if (p.cmd != kCmdRaceFormat || p.argLen != kRaceFormatArgs) return false;
    In i{p.args};
    return readFormat(i, out);
}

void Station::addPass(uint8_t seat, uint32_t ms, uint16_t peak) {
    if (waiting() == kKept) {
        if ((int16_t)(first_ - confirmed_) > 0) ++dropped_;
        ++first_;
    }
    Pass& p = kept_[next_ % kKept];
    p.id = next_++;
    if (next_ == kKept + 1) full_ = true;
    p.seat = seat;
    p.ms = ms;
    p.peak = peak;
}

bool Station::accept(const Poll& p, const uint32_t* raceFromMs) {
    if (!p.boot) {   // just started: what it confirmed before is still in kept_
        first_ = (uint16_t)(next_ - (full_ ? kKept : next_ - 1u));
        olderKept_ = false;
        // The last one before the race goes along: it shows that none of the race is missing.
        auto before = [&](uint16_t id) { return (int32_t)(kept_[id % kKept].ms - *raceFromMs) < 0; };
        while (raceFromMs && waiting() > 1 && (int16_t)(confirmed_ - first_) > 0 && before(first_) &&
               before((uint16_t)(first_ + 1)))
            ++first_, olderKept_ = true;
        statusLeft_ = 2;
    }
    if (p.boot == boot_) {
        // The ack confirms every pass up to it; one outside the passes held
        // (from before a drop, or garbage) confirms nothing.
        uint16_t confirmed = (uint16_t)(p.ack + 1 - first_);
        if (confirmed <= waiting()) {
            first_ = (uint16_t)(first_ + confirmed);
            if ((int16_t)(first_ - 1 - confirmed_) > 0) confirmed_ = (uint16_t)(first_ - 1);
        }
    }
    // A start sent before this boot was heard is not for it: a base station
    // that still wants it sends it again, now naming this boot.
    if (p.cmd == kCmdRaceStart && p.boot && p.boot != boot_) return false;
    return p.cmd != kCmdNone && p.cmdSeq != 0 && p.cmdSeq != cmdAck_;
}

bool Station::answers(const Poll& p, const State& s) const {
    if (p.cmd == kCmdGetSlots) return s.slotsCurrent;
    return p.cmd != kCmdGetRace || !waiting() || again();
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
    now.raceSum = raceSum(s.session.changes);
    now.refusedSeq = refusedSeq_;
    if (s.receiverStopped.known) now.health = (uint8_t)(kReceiverKnown | (s.receiverStopped.value ? kReceiverStopped : 0));
    if (s.resting) now.health |= kResting;
    if (olderKept_) now.health |= kOlderKept;
    if (s.utcNtp) now.health |= kUtcNtp;
    if (now != said_) statusLeft_ = 2;   // twice, in case one is lost
    said_ = now;
    if (otaCmd(p.cmd)) {
        type = lorapkt::kTypeGateOta;
        uint8_t info[ota::kInfoBytes];
        ota::encodeInfo(s.ota, info);
        memcpy(body + o.n, info, sizeof info);
        o.n += sizeof info;
    } else if (p.cmd == kCmdGetSlots && s.slotsCurrent && p.argLen == 1 && p.args[0] % kSlotsPerReply == 0 &&
        (first = p.args[0]) < kSeats) {
        type = lorapkt::kTypeGateSlots;
        o.u8(first);
        for (unsigned k = 0; k < kSlotsPerReply; ++k) {
            const Slot& sl = s.slots[first + k];
            o.u16((uint16_t)((sl.mhz & 0x7FFF) | (sl.on ? 0x8000 : 0)));
            o.u16(sl.threshold);
        }
    } else if (waiting() && !(again() && (p.cmd == kCmdGetRace || statusLeft_))) {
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
    } else if (p.cmd == kCmdGetRace && p.argLen == 1 &&
               (p.args[0] == kRaceHeader || p.args[0] < s.session.count)) {
        type = lorapkt::kTypeGateRace;
        o.u8(p.args[0]);
        if (p.args[0] == kRaceHeader) {
            o.u8(s.session.id);
            o.u8((uint8_t)s.session.state);
            writeFormat(o, s.session.format);
            o.u32(s.session.nextMs);
            o.u8((uint8_t)s.session.count);
        } else {
            unsigned n = s.session.count - p.args[0];
            if (n > kRoundsPerReply) n = kRoundsPerReply;
            o.u8((uint8_t)n);
            for (unsigned k = 0; k < n; ++k) writeRound(o, s.session.rounds[p.args[0] + k]);
        }
    } else if (statusLeft_ || ++sinceStatus_ >= kStatusEvery) {
        if (statusLeft_) --statusLeft_;
        sinceStatus_ = 0;
        type = lorapkt::kTypeGateStatus;
        o.u32(s.nowMs);
        o.u32(s.raceStartMs);
        o.u8(s.seatsOn);
        o.u8((uint8_t)s.pollRssi);
        o.u8((uint8_t)(unsent() < 255 ? unsent() : 255));
        for (unsigned k = 0; k < kSeats; ++k) o.u8((uint8_t)(s.levels[k] > 4095 ? 255 : s.levels[k] >> 4));
        o.u8(sum);
        o.u8((uint8_t)s.pollSnrQ);
        o.u8(s.pollsHeard);
        writePower(o, s.power);
        writeGps(o, s.gps);
        writeSaving(o, s.saving);
        o.u8(now.raceSum);
        o.u32((uint32_t)(s.utcMs / 1000));
        o.u16((uint16_t)(s.utcMs % 1000));
        o.u8(s.power.batPct.known ? clampU8(s.power.batPct.value) : 255);
        o.u8(refusedSeq_);
        o.u8((uint8_t)refused_);
        o.u8(now.health);
    } else {
        type = lorapkt::kTypeGateIdle;
    }
    return lorapkt::encode(type, seq, body, o.n, out, cap);
}

}  // namespace gate
