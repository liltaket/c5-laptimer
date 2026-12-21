// Firmware updates for the timer over the gate link, on the air.
//
// The base station drives it with gate link commands (gate_link.h,
// kCmdOta*); the timer answers each with its update state, kTypeGateOta:
//
//   the reply's common part (gate_link.h), then
//   0  kVersion
//   1  state (State)
//   2  error (Error)
//   3  bits: 0 update mode, 1 running image on trial, 2 confirmed this start,
//            3-7 gate link protocol version (0 from older timers means 1)
//   4  payload bytes taken in order (4)
//   8  the running image's ELF id (8, ota_manifest.h)
//   16 its version text (kInfoVersion bytes, NUL padded)
//
// The steps: kCmdOtaBegin carries the signed manifest; the timer checks it
// and that it may update (no race, battery), keeps it and restarts into its
// update mode, where it only answers the base station. There it prepares
// the other app slot (and checks a delta's from image) and is Ready.
// kCmdOtaFast names a faster modulation: the timer answers in the link's
// own, then both switch, and the payload goes in pieces:
//
//   kTypeOtaData (base -> timer): net (2), boot (2), piece (2), bits (bit 0:
//                send an ack now), then the piece's bytes (kPieceBytes,
//                the last one what is left)
//   kTypeOtaAckReq (base -> timer): net (2), boot (2)
//   kTypeOtaAck (timer -> base): net (2), boot (2), next (2) the first piece
//                it does not hold, room (1) how many pieces from next it
//                can take, then a bit per piece next .. next+31 it holds
//                (4), state, error
//
// The base sends a burst within the room, the last with bit 0, and sends
// what the ack lacks in the next. Either end that hears nothing from the
// other for kFastSilenceMs goes back to the link's modulation, so the link
// is never lost to the switch. When the timer has taken all of it, checked
// the image's hash and the image itself, it is Done; kCmdOtaCommit makes it
// start the new image, on trial (boot_policy.h), and kCmdOtaConfirm keeps it.
// kCmdOtaAbort leaves update mode for a normal start at any step.
//
// No ESP-IDF here: test/test_ota.cpp; the base station builds it too.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "hw_json.h"
#include "lora_air.h"
#include "lora_packet.h"
#include "ota_manifest.h"

namespace ota {

constexpr uint8_t kVersion = 1;
constexpr size_t kInfoVersion = 24;
constexpr size_t kInfoBytes = 16 + kInfoVersion;
constexpr size_t kDataHeader = 7;
constexpr size_t kPieceBytes = lorapkt::kMaxBody - kDataHeader;
constexpr size_t kAckBody = 15;
constexpr unsigned kAckBits = 32;
constexpr uint32_t kFastSilenceMs = 3000;
// The most pieces an update may have (the piece number's two bytes).
constexpr uint32_t kMaxPieces = 65535;

enum class State : uint8_t {
    Idle = 0,        // no update
    Restarting,      // the manifest is good: into update mode
    Preparing,       // update mode: the slot erased, a delta's from image checked
    Ready,           // waiting for the payload
    Receiving,       // taking the payload
    Verifying,       // all of it in: the hash and the image checked
    Done,            // the new image is good: waiting for kCmdOtaCommit
    Committing,      // starting the new image
    Failed,          // see the error; kCmdOtaAbort ends update mode
};
const char* name(State s);

enum class Error : uint8_t {
    None = 0,
    BadManifest,     // not a manifest of this version
    BadSignature,    // not signed with the timer's key
    Racing,          // a race is on, or passes wait for the base station
    Battery,         // battery too low, or the timer is turning off
    OnTrial,         // the running image is not kept yet: confirm it first
    TooBig,          // larger than the app slot
    WrongFrom,       // a delta for another image than the one the timer runs
    FromHash,        // the running image does not match the delta's from hash
    Flash,           // the slot could not be erased or written
    Payload,         // the payload does not unpack (bad zlib or patch)
    Size,            // the image came out the wrong size
    Hash,            // the image's hash does not match the manifest
    Image,           // the image check failed (not an app for this chip)
    NotNow,          // a command that does not fit the current step
    BadModulation,   // a fast modulation the timer does not take
    Timeout,         // update mode saw nothing from the base station for too long
    Memory,          // no memory for the update
};
const char* name(Error e);

struct Info {
    State state = State::Idle;
    Error error = Error::None;
    bool updateMode = false, onTrial = false, confirmed = false;
    uint8_t protocol = 1;
    uint32_t done = 0;
    uint8_t id[kIdBytes] = {};
    char version[kInfoVersion + 1] = {};
};
void encodeInfo(const Info& i, uint8_t (&out)[kInfoBytes]);
bool decodeInfo(const uint8_t* in, size_t n, Info& out);

struct Data {
    uint16_t net = 0, boot = 0, piece = 0;
    bool ackNow = false;
    uint8_t len = 0;
    const uint8_t* bytes = nullptr;   // into the packet decoded
};
size_t encodeData(const Data& d, uint16_t seq, uint8_t* out, size_t cap);
bool decodeData(const lorapkt::Packet& in, Data& out);
size_t encodeAckReq(uint16_t net, uint16_t boot, uint16_t seq, uint8_t* out, size_t cap);
bool decodeAckReq(const lorapkt::Packet& in, uint16_t* net, uint16_t* boot);

struct Ack {
    uint16_t net = 0, boot = 0, next = 0;
    uint8_t room = 0;
    uint32_t bits = 0;   // bit k: piece next + k is held
    State state = State::Idle;
    Error error = Error::None;
    // Counted since update mode began, modulo 256 (0 from a timer too old to
    // count): the pieces heard, and the packets the radio received with a bad
    // CRC. A piece sent and in neither was never heard at all, lost to a bad
    // header, or overwritten by the next packet before it could be read.
    uint8_t heard = 0, badCrc = 0;
};
size_t encodeAck(const Ack& a, uint16_t seq, uint8_t* out, size_t cap);
bool decodeAck(const lorapkt::Packet& in, Ack& out);

// Whether the battery allows an update: outside power, or a battery that
// is not low, not turning off, and reads at least kMinBatteryMv (about 20 %,
// 200 mV over the low-battery warning, power_logic.h). An update takes a
// minute or two; a battery that gives out halfway leaves the old image, but
// no timing until it is charged. A battery whose voltage is unknown does not
// count as enough.
constexpr int kMinBatteryMv = 3700;
inline bool batteryAllows(const hw::Power& p) {
    if (p.source != hw::Source::Battery) return true;
    return !p.low && !p.turningOff && p.batMv.known && p.batMv.value >= kMinBatteryMv;
}

// The pieces of a payload, and how long the one numbered i is.
inline uint32_t pieces(uint32_t payload) { return (payload + kPieceBytes - 1) / kPieceBytes; }
inline size_t pieceBytes(uint32_t payload, uint32_t i) {
    uint32_t left = payload - i * (uint32_t)kPieceBytes;
    return left < kPieceBytes ? left : kPieceBytes;
}

// The fast modulations the timer takes: SF5-SF8 at 812.5 or 1625 kHz.
bool fastAllowed(const air::Modulation& m);
constexpr size_t kFastArgs = 5;   // kCmdOtaFast: SF (1), bandwidth in Hz (4)
void fastArgs(const air::Modulation& m, uint8_t (&out)[kFastArgs]);
bool fastArgs(const uint8_t* args, size_t n, air::Modulation* out);

}  // namespace ota
