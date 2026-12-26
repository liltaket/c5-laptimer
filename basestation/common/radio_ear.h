// What pilots' radios say of their video channel. With VTX Admin on, an
// ExpressLRS radio tells it when the drone connects: an unencrypted ESP-NOW
// message on Wi-Fi channel 1 with one MSP v2 packet, function kSetChannel,
// whose payload begins with the channel, a number of two bytes. Sender and receiver address are both
// the pilot's UID, so it tells who as well.
//
// When: 1000 ms after the drone connects, and twice more with 500 ms between.
// A drone that connects again within 10 s gives nothing. One alone can come at
// any time, when goggles ask for it at their start. The payload is two bytes or
// more. The same radio may send many other messages from the same address.
//
// Listening only: nothing here writes a message, and nothing may ask for one.
// The answer to a question reaches the pilot's goggles too, and can move them
// to another channel. It is the channel the radio asked its drone for, not
// proof of what the drone sends.
//
// The UID stays in memory: not in the API, not in the log.
// No Arduino here: test/test_radio_ear.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace radioEar {

constexpr uint16_t kSetChannel = 89;
constexpr unsigned kBands = 6, kChannels = kBands * 8;

enum class What : uint8_t {
    NotEspNow,   // any other Wi-Fi frame: nothing of Heard is set
    Other,       // whole, but not a radio that tells its channel
    Damaged,     // ESP-NOW with something in it that is cut, damaged or odd
    Channel,
};

struct Heard {
    uint8_t from[6];
    uint16_t order;           // the sender's number for the frame: one sent again has the same
    bool again;               // the sender got no answer the time before
    uint8_t channel;          // band * 8 + channel, both from 0; the bands are A, B, E, F, R, L. Only with What::Channel
};

// Reads an 802.11 management frame of n bytes, without the check sum at its end.
What read(const uint8_t* frame, size_t n, Heard* out);

}  // namespace radioEar
