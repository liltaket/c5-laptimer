// The frames between the base station and the receiver board while the pilot
// flies a simulator. The board runs one program (modem/) that is the LoRa
// modem until the first kFollow and again after the next kConfig; between
// the two it only listens to the handset. The frames are framed as the
// modem's (modem_frame.h). While it follows, kHello is answered with a kInfo
// that ends in modem::kRadioOff, as the modem's radio is off, kTx with
// nothing, and both ways into the bootloader work as ever.
//
// Base -> board: kFollow (whom to follow, and at what rate), in any mode;
// kSpeed (a baud rate, uint32 little-endian), only while it follows.
// Board -> base: kSticks, each stick packet that passed its check, at once;
// kStatus every kStatusEveryMs, after a stick packet so that it is never in
// the way of one, and at once after each kFollow and kSpeedIs; kSpeedIs (as
// kSpeed) when it has changed its speed.
//
// The speed is modem::kBaud but for a while: the board takes kSpeed's when
// that is one of kSpeeds, and says so with a kSpeedIs at the new one. It
// goes back to modem::kBaud by itself when no good frame has come for
// kSpeedKeptMs, and before it answers a kConfig, so the base station sends
// kSpeed again now and then (sim_talk.h), and after a restart of either end
// both meet at modem::kBaud. So does esptool's way in.
//
// The UID is in kFollow only and never comes back. No Arduino here:
// test/test_sim.cpp.
#pragma once

#include "elrs_follow.h"
#include "modem_frame.h"

namespace sim {

constexpr char kModemName[] = "c5-gate-modem";   // and its version, in kInfo
constexpr unsigned kFollowsFrom = 7;             // the first version that follows a handset

enum Type : uint8_t { kFollow = 0x10, kSpeed = 0x12, kSticks = 0x90, kStatus = 0x91, kSpeedIs = 0x92 };   // clear of modem::Type
constexpr uint32_t kStatusEveryMs = 200;

// Both chips divide their UART's 80 MHz to exactly this one. Twice as much
// would save another 30 us for each stick packet.
constexpr uint32_t kFastBaud = 2000000;
constexpr uint32_t kSpeeds[] = {modem::kBaud, kFastBaud};
constexpr uint32_t kSpeedKeptMs = 300;
constexpr size_t kSpeedBytes = 4;
size_t encodeSpeed(uint32_t baud, uint8_t* out);
bool decodeSpeed(const uint8_t* data, size_t n, uint32_t* out);   // false unless it is one of kSpeeds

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
constexpr uint32_t wireUs(size_t bytes, uint32_t baud) { return (uint32_t)(bytes * 10000000ull / baud); }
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
