#include "gate_link.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "power_logic.h"
#include "saving_logic.h"
#include "wall_time.h"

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
constexpr unsigned kNeighbourShift = 5;
constexpr size_t kCommonOnAir = lorapkt::kHeader + 2;   // the net, in every packet
constexpr size_t kDetectSumBytes = 1;
constexpr uint8_t kGivesOlder = 0x01, kGivesSaved = 0x02, kGivesModes = 0x04, kListens = 0x10;   // can
// Firmware up to alpha.25 says 0x08 in the byte above for kCmdNear, and its
// SX1281 may hear nothing more until it is reset once it has been there and
// back. So that does not count, and this is in a byte of its own, sent only
// by a timer that takes it: the others' statuses are no longer for it.
constexpr uint8_t kGoesNear = 0x01;
constexpr uint8_t kListening = 0x20;   // likewise, and in a kTypeGateHeard
constexpr unsigned kHeardShift = 6;
constexpr uint16_t kHeardMhz = 5000;
constexpr uint32_t kHeardSinceMs = 2000;
static_assert(channels::kMinMhz >= kHeardMhz && channels::kMaxMhz < kHeardMhz + 0x400);
constexpr size_t kCanBytes = 1;
constexpr size_t kSavedAtBytes = 1;
constexpr size_t kNearByte = 1, kBadBytes = 2;   // after kStatusBody
constexpr size_t kStatusBody =
    kCommon + 11 + kSeats + 3 + kPowerBytes + kGpsBytes + kSavingArgs + kRaceStatusBytes + kBatPctBytes +
    kRefusedBytes + kDetectSumBytes + kCanBytes + kSavedAtBytes;
static_assert(lorapkt::kHeader + kStatusBody == gate::kStatusBytes, "the status as the header says");
constexpr size_t kDetectSeatBytes = 7;
constexpr size_t kDetectBody = kCommon + 2 + 3 + kSlotsPerReply * kDetectSeatBytes;
constexpr size_t kFindBody = kCommon + 4 + 2 * 3;
constexpr size_t kHeardBytes = 5;
static_assert(lorapkt::kHeader + kCommon + 2 + who::kMost * kHeardBytes <= kLongestReply, "who flies within kLongestReply");
constexpr size_t kSavedBody = kCommon + 2 + 4 + 2 + 2;   // and the records
constexpr size_t kSavedBytes = 10;
constexpr uint16_t kSavedClearing = 0x4000, kSavedMissing = 0x8000;
static_assert(laps::kAreas < kSavedClearing, "an area's id leaves room for these");
constexpr size_t kCanStatusBytes = kStatusBody - kSavedAtBytes;                // before the saved laps' place
constexpr size_t kDetectStatusBytes = kCanStatusBytes - kCanBytes;             // before what it can
constexpr size_t kRefusedStatusBytes = kDetectStatusBytes - kDetectSumBytes;   // before detectSum
constexpr size_t kBatPctStatusBytes = kRefusedStatusBytes - kRefusedBytes;     // before the refused command
constexpr size_t kRaceStatusEnd = kBatPctStatusBytes - kBatPctBytes;           // before the battery percent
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
static_assert(lorapkt::kHeader + kCommon + 1 + kSlotsPerReply * kSlotBytes == kSlotsBytes);
static_assert(kStatusBody + kNearByte + kBadBytes <= lorapkt::kMaxBody, "status fits one packet");
static_assert(lorapkt::kHeader + kCommon + 1 + kPassesPerReply * kPassBytes <= kLongestReply &&
                  lorapkt::kHeader + kStatusBody + kNearByte + kBadBytes <= kLongestReply &&
                  lorapkt::kHeader + kCommon + ota::kInfoBytes <= kLongestReply,
              "every reply within kLongestReply");
static_assert(lorapkt::kHeader + kSavedBody + kSavedPerReply * kSavedBytes <= kLongestReply, "a page of saved laps too");
static_assert(laps::kMaxBlocks * 256 <= 0xFFFF, "how far apart two places of an area can be");
static_assert(lorapkt::kHeader + kDetectBody <= kLongestReply, "a detect page within kLongestReply");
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

// Wire units in 16s; a level keeps 0 for unknown.
uint8_t level16(float v) { return isnan(v) ? 0 : (uint8_t)(v < 24 ? 1 : v >= 4072 ? 255 : (int)(v + 8) / 16); }
float level(uint8_t v) { return v ? v * 16.0f : NAN; }

void writeDetectSeat(Out& o, const DetectSeat& s) {
    o.u8((uint8_t)((s.own ? 1 : 0) | (s.adapt ? 2 : 0) | (uint8_t)s.cal << 2));
    o.u8((uint8_t)((uint8_t)s.state | s.held << 2));
    o.u8(s.sens), o.u8(s.enter), o.u8(s.exit), o.u8(s.floor), o.u8(s.peak);
}

void readDetectSeat(In& i, DetectSeat& s) {
    uint8_t flags = i.u8();
    s.own = flags & 1;
    s.adapt = flags & 2;
    s.cal = (detect::Cal)((flags >> 2) & 3);
    uint8_t found = i.u8();
    s.state = (detect::SeatState)(found & 3);
    s.held = (found >> 2) & 7;
    s.sens = i.u8(), s.enter = i.u8(), s.exit = i.u8(), s.floor = i.u8(), s.peak = i.u8();
}

// Whether the timer listens for who flies, and the last of who::View::changes.
uint8_t heardByte(const who::View& v) { return (uint8_t)((v.on ? kListening : 0) | v.changes << kHeardShift); }
void readHeard(uint8_t b, who::View& v) { v.on = b & kListening, v.changes = b >> kHeardShift; }

}  // namespace

uint32_t heardSince(uint32_t sent, uint32_t nowMs) {
    return nowMs - (uint32_t)(uint16_t)(nowMs / kHeardSinceMs - sent) * kHeardSinceMs - nowMs % kHeardSinceMs;
}

Detect packDetect(const detect::Common& common, const detect::SeatView (&views)[kSeats]) {
    Detect d;
    d.mode = common.mode;
    d.linked = common.linked;
    d.adapt = common.set.adapt;
    d.sens = (uint8_t)((common.set.sens + 8) / 16);
    d.drop = (uint8_t)((common.drop + 8) / 16);
    for (unsigned k = 0; k < kSeats; ++k) {
        const detect::SeatView& v = views[k];
        DetectSeat& s = d.seats[k];
        s.own = v.own;
        s.state = v.state;
        s.held = v.held;
        s.adapt = v.set.adapt;
        s.atThreshold = v.atThreshold;
        s.cal = v.cal;
        s.sens = (uint8_t)((v.set.sens + 8) / 16);
        s.enter = level16(v.enter);
        s.exit = level16(v.atThreshold ? v.exit : v.heldTop);
        s.floor = level16(v.floor);
        s.peak = level16(v.peak);
    }
    return d;
}

detect::Common commonSettings(const Detect& d) {
    detect::Common c;
    c.mode = d.mode;
    c.linked = d.linked;
    c.set.adapt = d.adapt;
    c.set.sens = (uint16_t)(d.sens * 16);
    c.drop = (uint16_t)(d.drop * 16);
    return c;
}

detect::SeatView seatView(const DetectSeat& s) {
    detect::SeatView v = {};
    v.own = s.own;
    v.state = s.state;
    v.held = s.held;
    v.set.adapt = s.adapt;
    v.set.sens = (uint16_t)(s.sens * 16);
    v.enter = level(s.enter);
    v.exit = v.heldTop = NAN;
    (s.atThreshold ? v.exit : v.heldTop) = level(s.exit);
    v.floor = level(s.floor);
    v.peak = level(s.peak);
    v.atThreshold = s.atThreshold;
    v.cal = s.cal;
    return v;
}

bool detectDiffers(const Detect& a, const Detect& b) {
    if (a.mode != b.mode || a.linked != b.linked || a.adapt != b.adapt || a.sens != b.sens || a.drop != b.drop)
        return true;
    // 4 steps of 16 wire units are 1 dB.
    auto moved = [](uint8_t x, uint8_t y) { return !x != !y || abs(x - y) > 4; };
    for (unsigned k = 0; k < kSeats; ++k) {
        const DetectSeat &p = a.seats[k], &q = b.seats[k];
        if (p.atThreshold != q.atThreshold || p.own != q.own || p.state != q.state || p.held != q.held ||
            p.adapt != q.adapt || p.cal != q.cal ||
            p.sens != q.sens || moved(p.enter, q.enter) || moved(p.exit, q.exit) ||
            moved(p.floor, q.floor) || moved(p.peak, q.peak))
            return true;
    }
    return false;
}

void detectArgs(const detect::Change& c, uint8_t (&out)[kDetectArgs]) {
    Out o{out};
    o.u8((uint8_t)c.seat);
    o.u8(c.has);
    o.u8((uint8_t)((c.linked ? 1 : 0) | (c.own ? 2 : 0) | (c.adapt ? 4 : 0) | (uint8_t)c.mode << 3));
    o.u16(c.sens);
    o.u16(c.drop);
    o.u16(c.peak);
}

void calibrateArgs(const detect::Change& c, uint8_t (&out)[kCalibrateArgs]) {
    out[0] = c.seats;
    out[1] = (uint8_t)c.step;
}

bool detectChange(const Poll& p, detect::Change& out) {
    out = detect::Change();
    In i{p.args};
    if (p.cmd == kCmdCalibrate) {
        if (p.argLen != kCalibrateArgs) return false;
        out.calibrate = true;
        out.seat = -1;
        out.seats = i.u8();
        uint8_t step = i.u8();
        out.step = (detect::Step)step;
        return out.seats && step <= (uint8_t)detect::Step::Cancel;
    }
    if (p.cmd != kCmdDetect || p.argLen != kDetectArgs) return false;
    out.seat = (int8_t)i.u8();
    out.has = i.u8();
    uint8_t flags = i.u8();
    out.linked = flags & 1;
    out.own = flags & 2;
    out.adapt = flags & 4;
    uint8_t mode = flags >> 3;
    out.mode = (detect::Mode)mode;
    out.sens = i.u16();
    out.drop = i.u16();
    out.peak = i.u16();
    // The finder refuses values out of range itself (detect::Detector::apply).
    return out.seat >= -1 && out.seat < (int)kSeats && out.has && !(out.has & 0x80) &&
           mode <= (uint8_t)detect::Mode::Tuned;
}

bool forGuests(uint8_t cmd) {
    switch (cmd) {
    case kCmdNone:
    case kCmdRaceStart:
    case kCmdRaceStop:
    case kCmdRaceFormat:
    case kCmdLapRFRace:
    case kCmdSetSlot:
    case kCmdFind:
    case kCmdListen:
    case kCmdUnpair:   // done with it
    case kCmdOwner:    // the guest's name
    case kCmdGetSlots:
    case kCmdGetRace:
    case kCmdGetDetect:
    case kCmdGetFind:
    case kCmdGetHeard:
    case kCmdGetOlder:
    case kCmdOtaInfo: return true;
    default: return false;
    }
}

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
    case Refusal::NotTuned: return "its pass detection is not in mode tuned";
    case Refusal::Borrowed: return "only its owner may";
    }
    return "for a reason this base station does not know";
}

bool asksOlder(const Poll& p) { return p.cmd == kCmdGetSlots && !p.cmdSeq; }
void askOlder(Poll& p) {
    p.net = kDefaultNet;
    p.boot = 0xFFFF;   // no start of its: it confirms no passes
    p.cmd = kCmdGetSlots;
    p.argLen = 1;   // from seat 0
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

size_t encodeLent(uint16_t net, uint16_t boot, uint8_t race, const char* to, uint8_t off, uint16_t seq, uint8_t* out, size_t cap) {
    uint8_t body[kCommon + kLentName];
    Out o{body};
    o.u16(net);
    o.u16(boot);
    o.u8(0);
    o.u8(race);
    size_t n = strnlen(to, kLentName);
    if (n > kLentName - 2)   // cut between two characters
        for (n = kLentName - 2; n && ((uint8_t)to[n] & 0xC0) == 0x80; --n) {}
    memcpy(body + o.n, to, n);
    o.n += n;
    o.u8(0);
    o.u8(off);
    return lorapkt::encode(lorapkt::kTypeGateLent, seq, body, o.n, out, cap);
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
        if (in.len < kRefusedStatusBytes && in.len != kBatPctStatusBytes && in.len != kRaceStatusEnd && in.len != kSavingStatusBytes &&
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
        out.haveRefused = in.len >= kRefusedStatusBytes;
        if (out.haveRefused) {
            out.refusedSeq = i.u8();
            out.refused = (Refusal)i.u8();
            uint8_t health = i.u8();
            if (health & kReceiverKnown) out.receiverStopped.set(health & kReceiverStopped);
            out.resting = health & kResting;
            out.olderKept = health & kOlderKept;
            out.utcNtp = health & kUtcNtp;
            out.neighbours = health >> kNeighbourShift;
        }
        if (in.len >= kDetectStatusBytes) out.detectSum = i.u8();
        if (in.len >= kCanStatusBytes) {
            const uint8_t can = i.u8();
            out.givesOlder = can & kGivesOlder;
            out.givesSaved = can & kGivesSaved && in.len >= kStatusBody;
            out.givesModes = can & kGivesModes;
            out.listens = can & kListens;
            readHeard(can, out.heard);
        }
        if (in.len >= kStatusBody) out.savedAt = i.u8();
        if (in.len > kStatusBody) out.goesNear = i.u8() & kGoesNear;
        out.haveBad = in.len >= kStatusBody + kNearByte + kBadBytes;   // trailing bytes from newer timers are ignored
        if (out.haveBad) out.badCrc = i.u8(), out.badHeader = i.u8();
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
    case lorapkt::kTypeGateDetect: {
        if (in.len != kDetectBody) return false;
        out.first = i.u8();
        if (out.first % kSlotsPerReply || out.first >= kSeats) return false;
        out.detectSum = i.u8();
        uint8_t flags = i.u8();
        out.detect.linked = flags & 1;
        uint8_t mode = (flags >> 1) & 3;
        if (mode > (uint8_t)detect::Mode::Tuned) return false;
        out.detect.mode = (detect::Mode)mode;
        out.detect.adapt = flags & 8;
        out.detect.sens = i.u8();
        out.detect.drop = i.u8();
        for (unsigned k = 0; k < kSlotsPerReply; ++k) {
            DetectSeat& seat = out.detect.seats[out.first + k];
            readDetectSeat(i, seat);
            seat.atThreshold = flags >> (4 + k) & 1;
        }
        return out.detectSum != 0;
    }
    case lorapkt::kTypeGateFind: {
        if (in.len != kFindBody) return false;
        uint8_t state = i.u8();
        out.find.n = i.u8();
        out.find.left = i.u8();
        out.find.count = i.u8();
        for (find::Signal& g : out.find.signals) g.mhz = i.u16(), g.db = i.u8();
        out.find.state = (find::State)state;
        return state <= (uint8_t)find::State::None && out.find.count <= 2;
    }
    case lorapkt::kTypeGateSaved:
    case lorapkt::kTypeGateModes: {
        if (in.len < kSavedBody) return false;
        SavedPage& s = out.saved;
        const uint16_t area = i.u16();
        s.area = area & laps::kAreas;
        s.clearing = area & kSavedClearing;
        s.missing = area & kSavedMissing;
        s.first = i.u32();
        const uint16_t above = i.u16(), start = i.u16();
        while (i.n < in.len) {
            const uint8_t kind = in.body[i.n] >> 4;
            const bool one = in.type == lorapkt::kTypeGateSaved ? kind >= (uint8_t)laps::Kind::Pass && kind <= (uint8_t)laps::Kind::LoanEnd
                             : kind == (uint8_t)laps::Kind::Date || kind == (uint8_t)laps::Kind::Mode || kind == (uint8_t)laps::Kind::Battery;
            if (s.count == kSavedPerReply || !one || in.len - i.n < kSavedBytes)
                return false;
            laps::Record& r = s.records[s.count++];
            r.kind = (laps::Kind)kind;
            r.low = i.u8() & 15;
            r.more = i.u8();
            r.start = start;
            r.number = i.u16();
            r.ms = i.u32();
            r.value = i.u16();
        }
        if (!s.count) {
            s.before = s.first, s.first = 0;
            return s.area && !above;
        }
        s.before = above ? s.first + above : 0;
        return s.area && s.first && s.first % 256 < laps::kPerBlock && (!above || s.before > s.first);
    }
    case lorapkt::kTypeGateHeard: {
        if (in.len < kCommon + 2) return false;
        readHeard(i.u8(), out.heard);
        out.heard.count = i.u8();
        if (out.heard.count > who::kMost || in.len != kCommon + 2 + out.heard.count * kHeardBytes) return false;
        for (unsigned k = 0; k < out.heard.count; ++k) {
            who::View::Item& h = out.heard.items[k];
            const uint16_t at = i.u16();
            h.mhz = (uint16_t)(kHeardMhz + (at & 0x3FF)), h.db = (uint8_t)(at >> 10), h.ago = i.u8();
            h.sinceMs = i.u16();   // heardSince()
        }
        return true;
    }
    case lorapkt::kTypeGateIdle:
        return in.len == kCommon;
    case lorapkt::kTypeGateLent:
        if (in.len > kCommon + kLentName) return false;
        memcpy(out.lentTo, in.body + kCommon, in.len - kCommon);
        if (kCommon + strlen(out.lentTo) + 2 == in.len) out.lentMore = true, out.lentOff = in.body[in.len - 1];
        return true;
    case lorapkt::kTypeGateOta:
        return ota::decodeInfo(in.body + kCommon, in.len - kCommon, out.ota);
    case lorapkt::kTypeGatePasses:
    case lorapkt::kTypeGateOlder:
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
            out.slots[k].owners = f & 0x4000;
            out.slots[k].mhz = f & 0x3FFF;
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

bool savedArgs(const Poll& p, laps::Place* before) {
    if ((p.cmd != kCmdGetSaved && p.cmd != kCmdGetModes) || p.argLen != 4) return false;
    In i{p.args};
    *before = i.u32();
    return true;
}

void clearSavedArgs(uint16_t area, laps::Place upTo, uint8_t (&out)[kClearSavedArgs]) {
    Out o{out};
    o.u16(area);
    o.u32(upTo);
}

bool clearSavedArgs(const Poll& p, uint16_t* area, laps::Place* upTo) {
    if (p.cmd != kCmdClearSaved || p.argLen != kClearSavedArgs) return false;
    In i{p.args};
    *area = i.u16();
    *upTo = i.u32();
    return true;
}

void nearArgs(uint32_t fromMs, uint16_t holdMs, uint8_t (&out)[kNearArgs]) {
    Out o{out};
    o.u32(fromMs);
    o.u16(holdMs);
}

bool nearArgs(const Poll& p, uint32_t* fromMs, uint16_t* holdMs) {
    if (p.cmd != kCmdNear || p.argLen != kNearArgs) return false;
    In i{p.args};
    *fromMs = i.u32();
    *holdMs = i.u16();
    return true;
}

void timeArgs(const laps::Record& date, uint8_t (&out)[kTimeArgs]) {
    Out o{out};
    o.u16(date.start);
    o.u32(date.ms);
    o.u16(date.number);
    o.u16(date.value);
    o.u8(date.more);
}

bool timeArgs(const Poll& p, laps::Record* date) {
    if (p.cmd != kCmdTime || p.argLen != kTimeArgs) return false;
    In i{p.args};
    *date = laps::Record();
    date->kind = laps::Kind::Date;
    date->start = i.u16();
    date->ms = i.u32();
    date->number = i.u16();
    date->value = i.u16();
    date->more = i.u8();
    return date->more >= (uint8_t)walltime::From::Page && date->more <= (uint8_t)walltime::From::Gps;
}

void Station::addPass(uint8_t seat, uint32_t ms, uint16_t peak, uint16_t mhz) {
    if (full_ && (int16_t)(oldest() - (guest_ ? ownerHas_ : confirmed_)) > 0) ++dropped_;
    if (waiting() == kKept) ++first_;
    Pass& p = kept_[next_ % kKept];
    p.id = next_++;
    if (next_ == kKept + 1) full_ = true;
    p.seat = seat;
    p.ms = ms;
    p.peak = peak;
    p.mhz = mhz;
    if (from_ == oldest()) since_ = false;
}

void Station::serve(bool guest) {
    if (!guest_) ownerHas_ = confirmed_, ownerOlder_ = olderKept_;
    guest_ = since_ = guest;
    olderKept_ = !guest && ownerOlder_;
    if (guest) {
        from_ = first_ = next_;
        confirmed_ = (uint16_t)(next_ - 1);
        return;
    }
    first_ = oldest();
    confirmed_ = ownerHas_;
}

uint16_t netOnAir(const uint8_t* air, size_t n) {
    if (n < kCommonOnAir || air[0] != lorapkt::kMagic || air[2] < lorapkt::kTypeGatePoll || air[2] >= lorapkt::kTypePairFind) return 0;
    const uint16_t net = (uint16_t)(air[lorapkt::kHeader] | air[lorapkt::kHeader + 1] << 8);
    lorapkt::Packet p;
    Poll q;
    if (net == kDefaultNet && lorapkt::decode(air, n, p) && decodePoll(p, q) && asksOlder(q)) return 0;
    return net;
}

void Station::overhear(const uint8_t* air, size_t n, uint32_t nowMs) {
    const uint16_t net = netOnAir(air, n);
    if (!net) return;
    auto* at = &others_[0];
    for (auto& o : others_) {
        if (o.net == net) {
            at = &o;
            break;
        }
        if (at->net && (!o.net || nowMs - o.ms > nowMs - at->ms)) at = &o;
    }
    *at = {net, nowMs};
}

bool Station::accept(const Poll& p, const uint32_t* raceFromMs) {
    if (!p.boot) {   // just started: what it confirmed before is still in kept_
        first_ = given();
        if (p.ack == kNewestFirst) {
            uint16_t back = waiting() < kPassesPerReply ? waiting() : kPassesPerReply;
            const uint16_t unsent = (uint16_t)(next_ - 1 - confirmed_);
            if (unsent > back) back = unsent < waiting() ? unsent : waiting();
            first_ = (uint16_t)(next_ - back);
        }
        olderKept_ = first_ != given();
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
    // A start or a restart sent before this boot was heard is not for it: a
    // base station that still wants it sends it again, now naming this boot.
    if ((p.cmd == kCmdRaceStart || p.cmd == kCmdRestart) && p.boot && p.boot != boot_) return false;
    return p.cmd != kCmdNone && p.cmdSeq != 0 && p.cmdSeq != cmdAck_;
}

bool Station::answers(const Poll& p, const State& s) const {
    if (p.cmd == kCmdGetSlots) return s.slotsCurrent;
    if (p.cmd == kCmdGetDetect && !s.detectCurrent) return false;
    if (p.cmd == kCmdGetOlder) return !waiting() && !statusLeft_;
    if (p.cmd == kCmdGetSaved || p.cmd == kCmdGetModes) return !waiting() && !statusLeft_ && s.saved;
    return (p.cmd != kCmdGetRace && p.cmd != kCmdGetDetect && p.cmd != kCmdGetFind && p.cmd != kCmdGetHeard) || !waiting() || again();
}

size_t Station::reply(const Poll& p, const State& s, uint16_t seq, uint8_t* out, size_t cap) {
    uint8_t body[lorapkt::kMaxBody];
    Out o{body};
    o.u16(net_);
    o.u16(boot_);
    o.u8(cmdAck_);
    o.u8(s.race);
    auto writePasses = [&](uint16_t from, unsigned n) {
        if (n > kPassesPerReply) n = kPassesPerReply;
        o.u8((uint8_t)n);
        for (unsigned k = 0; k < n; ++k) {
            const Pass& ps = kept_[(uint16_t)(from + k) % kKept];
            o.u16(ps.id);
            o.u8(ps.seat);
            o.u32(ps.ms);
            o.u16(ps.peak);
        }
    };
    uint8_t type;
    uint8_t first = 0;
    uint8_t sum = s.slotsCurrent ? seatsSum(s.slots) : 0;
    Said now;
    now.race = s.race;
    now.seatsOn = s.seatsOn;
    now.seatsSum = sum;
    now.raceStartMs = s.raceStartMs;
    now.raceSum = raceSum(s.session.changes);
    if (s.detectCurrent && (!detectChanges_ || detectDiffers(detect_, s.detect))) {
        detect_ = s.detect;
        ++detectChanges_;
    }
    now.detectSum = detectChanges_ ? (uint8_t)(detectChanges_ % 255 + 1) : 0;
    now.refusedSeq = refusedSeq_;
    now.heard = heardByte(s.heard);
    if (s.receiverStopped.known) now.health = (uint8_t)(kReceiverKnown | (s.receiverStopped.value ? kReceiverStopped : 0));
    if (s.resting) now.health |= kResting;
    if (olderKept_) now.health |= kOlderKept;
    if (s.utcNtp) now.health |= kUtcNtp;
    unsigned neighbours = 0;
    for (const auto& o : others_) neighbours += o.net && s.nowMs - o.ms < kNeighbourMs;
    now.health |= (uint8_t)(neighbours << kNeighbourShift);
    if (now != said_) statusLeft_ = 2;   // twice, in case one is lost
    said_ = now;
    const bool passes = waiting() && !(again() && (p.cmd == kCmdGetRace || p.cmd == kCmdGetDetect || p.cmd == kCmdGetFind ||
                                                   p.cmd == kCmdGetHeard || statusLeft_));
    // With a new pass for every poll a status would never go out.
    const bool statusFirst = passes && passesFirst_ >= (statusLeft_ ? kPassesBeforeNews : kPassesBeforeStatus);
    const uint8_t cmd = statusFirst ? (uint8_t)kCmdNone : p.cmd;   // answers() has said no to those below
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
            o.u16((uint16_t)((sl.mhz & 0x3FFF) | (sl.on ? 0x8000 : 0) | (sl.owners ? 0x4000 : 0)));
            o.u16(sl.threshold);
        }
    } else if (passes && !statusFirst) {
        ++passesFirst_;
        type = lorapkt::kTypeGatePasses;
        writePasses(first_, waiting());
    } else if (cmd == kCmdGetOlder && p.argLen == 2 && !statusLeft_) {
        type = lorapkt::kTypeGateOlder;
        const uint16_t before = (uint16_t)(p.args[0] | p.args[1] << 8), held = (uint16_t)(before - given());
        // One outside the passes it may have: it has none before it either.
        const unsigned n = held > (uint16_t)(next_ - given()) ? 0 : held < kPassesPerReply ? held : kPassesPerReply;
        writePasses((uint16_t)(before - n), n);
    } else if ((cmd == kCmdGetSaved || cmd == kCmdGetModes) && s.saved && !statusLeft_) {
        type = cmd == kCmdGetSaved ? lorapkt::kTypeGateSaved : lorapkt::kTypeGateModes;
        const SavedPage& v = *s.saved;
        const laps::Place above = v.count && v.before ? v.before - v.first : 0;
        o.u16((uint16_t)(v.area | (v.clearing ? kSavedClearing : 0) | (v.missing ? kSavedMissing : 0)));
        o.u32(v.count ? v.first : v.before);
        o.u16((uint16_t)(above < 0xFFFF ? above : 0xFFFF));
        o.u16(v.count ? v.records[0].start : 0);
        for (unsigned k = 0; k < v.count; ++k) {
            const laps::Record& r = v.records[k];
            o.u8((uint8_t)((uint8_t)r.kind << 4 | (r.low & 15)));
            o.u8(r.more);
            o.u16(r.number);
            o.u32(r.ms);
            o.u16(r.value);
        }
    } else if (cmd == kCmdGetDetect && s.detectCurrent && p.argLen == 1 && p.args[0] % kSlotsPerReply == 0 &&
               (first = p.args[0]) < kSeats) {
        type = lorapkt::kTypeGateDetect;
        o.u8(first);
        o.u8(now.detectSum);
        uint8_t at = 0;
        for (unsigned k = 0; k < kSlotsPerReply; ++k) at |= (uint8_t)(detect_.seats[first + k].atThreshold << (4 + k));
        o.u8((uint8_t)((detect_.linked ? 1 : 0) | (uint8_t)detect_.mode << 1 | (detect_.adapt ? 8 : 0) | at));
        o.u8(detect_.sens);
        o.u8(detect_.drop);
        for (unsigned k = 0; k < kSlotsPerReply; ++k) writeDetectSeat(o, detect_.seats[first + k]);
    } else if (cmd == kCmdGetFind) {
        type = lorapkt::kTypeGateFind;
        o.u8((uint8_t)s.find.state);
        o.u8(s.find.n);
        o.u8(s.find.left);
        o.u8(s.find.count);
        for (const find::Signal& g : s.find.signals) o.u16(g.mhz), o.u8(g.db);
    } else if (cmd == kCmdGetHeard) {
        type = lorapkt::kTypeGateHeard;
        o.u8(now.heard);
        o.u8(s.heard.count);
        for (unsigned k = 0; k < s.heard.count; ++k) {
            const who::View::Item& h = s.heard.items[k];
            o.u16((uint16_t)((h.mhz - kHeardMhz) | (h.db < 63 ? h.db : 63) << 10));
            o.u8(h.ago);
            o.u16((uint16_t)(h.sinceMs / kHeardSinceMs));
        }
    } else if (cmd == kCmdGetRace && p.argLen == 1 &&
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
    } else if (statusFirst || statusLeft_ || ++sinceStatus_ >= kStatusEvery) {
        if (statusLeft_) --statusLeft_;
        sinceStatus_ = 0, passesFirst_ = 0;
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
        o.u8(now.detectSum);
        o.u8((uint8_t)(kGivesOlder | (s.givesSaved ? kGivesSaved : 0) | (s.givesModes ? kGivesModes : 0) |
                       (s.heard.works ? kListens : 0) | now.heard));
        o.u8(s.savedAt);
        if (s.goesNear || s.countsBad) o.u8(s.goesNear ? kGoesNear : 0);
        if (s.countsBad) o.u8(s.badCrc), o.u8(s.badHeader);
    } else {
        type = lorapkt::kTypeGateIdle;
    }
    return lorapkt::encode(type, seq, body, o.n, out, cap);
}

}  // namespace gate
