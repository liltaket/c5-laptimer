// The header in front of every LoRa packet the timer sends or accepts: the
// hardware test and the gate link to a base station (gate_link.h). The radio
// adds and checks the CRC.
//
//   0  kMagic
//   1  kVersion
//   2  type (Type)
//   3  sequence, low byte first (2 bytes)
//   5  payload length
//   6  payload, at most kMaxBody bytes
//
// No ESP-IDF here: test/test_lora.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "sx1281.h"

namespace lorapkt {

constexpr uint8_t kMagic = 0xC5;
constexpr uint8_t kVersion = 1;
constexpr size_t kHeader = 6;
constexpr size_t kMaxBody = sx::kMaxPayload - kHeader;

// Numbers are kept once given out.
enum Type : uint8_t {
    kTypeTest = 0x01,         // POST /api/hw/test {"what":"lora_tx"}
    kTypeGatePoll = 0x10,     // base station -> timer (gate_link.h)
    kTypeGateStatus = 0x11,   // timer -> base station
    kTypeGatePasses = 0x12,
    kTypeGateSlots = 0x13,
    kTypeGateIdle = 0x14,
    // 0x15 was a pass the timer sent without a poll.
    kTypeGateRace = 0x16,     // timer -> base: the race session (kCmdGetRace)
    kTypeGateDetect = 0x17,   // timer -> base: pass detection, a page of seats (kCmdGetDetect)
    kTypeGateFind = 0x18,     // timer -> base: the search for a channel (kCmdGetFind)
    kTypeGateLent = 0x19,     // timer -> base: to its owner's poll while it is lent
    kTypeGateOlder = 0x1A,    // timer -> base: passes from before those it has (kCmdGetOlder)
    kTypeGateSaved = 0x1B,    // timer -> base: laps from its flash (kCmdGetSaved)
    kTypeGateModes = 0x1C,    // timer -> base: its power modes, from there too (kCmdGetModes)
    kTypeGateHeard = 0x1D,    // timer -> base: who flies (kCmdGetHeard)
    kTypeGateOta = 0x20,      // timer -> base: the update state (ota_proto.h)
    kTypeOtaData = 0x21,      // base -> timer: a piece of a firmware update
    kTypeOtaAck = 0x22,       // timer -> base: which pieces it holds
    kTypeOtaAckReq = 0x23,    // base -> timer: send an ack now
    kTypeHello = 0x30,        // base -> timer: starts a session of a pair (seal.h)
    kTypeHelloBack = 0x31,    // timer -> base: the answer
    kTypeHelloAsk = 0x32,     // timer -> base: it has no session, please a hello
    kTypePairFind = 0x40,     // pairing (pairing.h)
    kTypePairHere = 0x41,
    kTypePairStart = 0x42,
    kTypePairKey = 0x43,
    kTypePairOpen = 0x44,
    kTypePairRow = 0x45,
    kTypePairAdd = 0x46,
    kTypePairDone = 0x47,
    kTypePairNo = 0x48,
    kTypePairCancel = 0x49,
};

struct Packet {
    uint8_t type = 0;
    uint16_t seq = 0;
    uint8_t len = 0;
    uint8_t body[kMaxBody] = {};
};

// Writes header and body into out (at least kHeader + len bytes); returns the
// size, or 0 if len is over kMaxBody.
size_t encode(uint8_t type, uint16_t seq, const uint8_t* body, size_t len, uint8_t* out, size_t cap);
// False for anything not in this format (another LoRa user on our frequency,
// another version, a length that does not match).
bool decode(const uint8_t* data, size_t size, Packet& out);

}  // namespace lorapkt
