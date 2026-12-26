// Eight radios that do not exist, for measuring what the base station hears.
// The sender is main.cpp beside this, on a loose board. The base station knows
// nothing of them: to it they are strangers (common/ear_news.h), or pilots'
// radios once it has been given their UIDs.
//
// Goggles and radios with the same UID would change channel, so theirs belong
// to nobody: drawn at random once, 86:B1:90:C3:B7:60 to 67. A real one is the
// start of an MD5: that a phrase gives any of the eight is one chance in
// 17 million million. Not a row of numbers somebody could have typed.
//
// No Arduino here: test/test_radio_ear.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "msp.h"
#include "radio_ear.h"

namespace madeUp {

constexpr unsigned kRadios = 8;
constexpr uint8_t kFirst[6] = {0x86, 0xB1, 0x90, 0xC3, 0xB7, 0x60};
constexpr unsigned kTimes = 3;   // a radio tells its channel so many times
// What a radio with telemetry or head tracking sends besides, so many times a second.
constexpr unsigned kTalker = 0, kTalkEveryMs = 1000 / 50;
constexpr uint16_t kTalk = 0x7A5C;   // no function of anybody's
// The channel, a zero, and the number of the news, the same all kTimes.
constexpr size_t kPayload = 4, kMessage = msp::kAround + kPayload;   // talk is as long

inline void uid(unsigned radio, uint8_t* out) {
    memcpy(out, kFirst, sizeof kFirst);
    out[5] = (uint8_t)(out[5] + radio);
}
// R1 to R8.
constexpr uint8_t channel(unsigned radio) { return (uint8_t)(4 * 8 + radio); }

// out: kMessage.
inline void message(unsigned radio, uint16_t number, uint8_t* out) {
    const uint8_t payload[kPayload] = {channel(radio), 0, (uint8_t)number, (uint8_t)(number >> 8)};
    msp::put(radioEar::kSetChannel, payload, kPayload, out, kMessage);
}
// The talker's other message. out: kMessage.
inline void talk(uint32_t number, uint8_t* out) {
    const uint8_t payload[kPayload] = {(uint8_t)number, (uint8_t)(number >> 8), (uint8_t)(number >> 16), (uint8_t)(number >> 24)};
    msp::put(kTalk, payload, kPayload, out, kMessage);
}

}  // namespace madeUp
