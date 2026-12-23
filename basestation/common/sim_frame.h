// The frames between the base station and the receiver board while the pilot
// flies a simulator: the board runs modem/sim/ instead of the modem then.
// They are framed as the modem's (modem_frame.h), at its baud rate, and the
// board answers the modem's kHello with a kInfo that starts with kSimName;
// a base station can so tell the two apart. It obeys both of the modem's
// ways into the bootloader too.
//
// Base -> board: kFollow (whom to follow, and at what rate).
// Board -> base: kSticks, each stick packet that passed its check, at once;
// kStatus every kStatusEveryMs, after a stick packet so that it is never in
// the way of one.
// The UID is in kFollow only and never comes back. No Arduino here:
// test/test_sim.cpp.
#pragma once

#include "elrs_follow.h"
#include "modem_frame.h"

namespace sim {

constexpr char kSimName[] = "c5-sim-receiver";
constexpr char kModemName[] = "c5-gate-modem";

enum Type : uint8_t { kFollow = 0x10, kSticks = 0x90, kStatus = 0x91 };   // clear of modem::Type
constexpr uint32_t kStatusEveryMs = 200;

// id: a number for this order, not 0. An order for the same UID and rate as
// before keeps following and only starts the counts again. The board's
// status names the last order it took, so one that got lost is sent again.
struct Follow {
    uint8_t id = 0;
    uint8_t rate = 0;   // its number in sync packets
    uint8_t uid[elrs::kUidBytes] = {};
};
constexpr size_t kFollowBytes = 2 + elrs::kUidBytes;
size_t encodeFollow(const Follow& f, uint8_t* out);
bool decodeFollow(const uint8_t* data, size_t n, Follow* out);

// The packet's bytes 1 to 6, its slot counter, and how long the board had
// it: from the end of the packet until the frame's first byte went out, in
// steps of kHeldStepUs, 255 for that and more. The switch mode is in bit 6
// of the packet's byte 6, which says nothing about the sticks (elrs_air.h).
struct Sticks {
    uint8_t content[6] = {};
    uint8_t counter = 0;
    uint8_t switches = 0;
    uint32_t heldUs = 0;
};
constexpr size_t kSticksBytes = 8;
constexpr size_t kSticksFrame = kSticksBytes + 4;
constexpr uint32_t kHeldStepUs = 4;
// Ten bits a byte.
constexpr uint32_t wireUs(size_t bytes) { return (uint32_t)(bytes * 10000000ull / modem::kBaud); }
size_t encodeSticks(const Sticks& s, uint8_t* out);
bool decodeSticks(const uint8_t* data, size_t n, Sticks* out);

enum class Radio : uint8_t { Off, On, Dead };   // Dead: it does not answer the board
struct Status {
    uint8_t id = 0;           // of the order it follows, 0 none yet
    Radio radio = Radio::Off;
    elrs::State state = elrs::State::Nothing;
    uint8_t otherRate = 0, switches = 0, silentEvery = 0;
    int16_t ppm = 0;
    elrs::Counts counts;
};
constexpr size_t kStatusBytes = 8 + 7 * 4;
size_t encodeStatus(const Status& s, uint8_t* out);
bool decodeStatus(const uint8_t* data, size_t n, Status* out);
static_assert(kSticksFrame + kStatusBytes + 4 < 0x7F, "both fit the board's UART FIFO, so it never waits");

}  // namespace sim
