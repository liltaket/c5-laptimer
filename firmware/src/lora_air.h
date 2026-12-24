// The gate link's LoRa modulation and the time a packet takes on the air.
// The timer's driver (sx1281.cpp) and the base station's modem use the same
// modulation. Passes and commands go at once (gate_link.h) and passes carry
// the timer's own times, so a slower link costs little latency.
//
// Power: in Sweden (PTSFS 2025:1, 3 kap.) a fixed-frequency signal this
// narrow may radiate 25 mW e.i.r.p. under 186 § (2400-2483.5 MHz, any use,
// no limit on transmit time, so neither end counts its time on the air). The data-transmission rule, 188 §, allows
// 100 mW but at most 10 mW per MHz unless the signal hops, which here
// means 10 mW. Both ends keep under kMaxEirpDbm with kAntennaDbi of gain.
//
// Formula and limits: Semtech SX1280/SX1281 datasheet rev 3.3, sections
// 7.4.4.1 (time on air) and 7.4.4 (SNR limit per spreading factor).
// No ESP-IDF here: test/test_lora.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace air {

// Coding rate 4/5, explicit header, CRC on, kPreambleSymbols, always.
struct Modulation {
    uint8_t sf;      // spreading factor 5-12
    uint32_t bwHz;   // 203125, 406250, 812500 or 1625000
};

constexpr int kMaxEirpDbm = 14;   // 25 mW
constexpr int kAntennaDbi = 2;    // the small dipoles on both ends; a bigger antenna needs less power
constexpr uint8_t kPreambleSymbols = 12;
// SF10 at 406 kHz: a poll or a short reply takes about 100 ms, a reply with
// five passes about 200 ms. Measured through two walls with both ends turned down (timer -18 dBm, modem -10 dBm): SF7 at 812 kHz lost 17% of the
// replies at 2.6 dB above its SNR limit, SF10 at 406 kHz none at 12.7 dB.
// SF9 at 203 kHz gave the same margin with a slower poll.
constexpr Modulation kModulation = {10, 406250};
// For a base station that follows several timers near it (gate::kCmdNear): a
// third of the time on the air, for 6 dB less reach.
constexpr Modulation kNear = {8, 406250};

constexpr bool operator==(const Modulation& a, const Modulation& b) { return a.sf == b.sf && a.bwHz == b.bwHz; }
bool valid(const Modulation& m);
// Whether all of the signal, at a centre in kHz, is inside the band.
constexpr bool inBand(uint32_t khz, const Modulation& m) {
    return khz * 1000ull >= 2400000000ull + m.bwHz / 2 && khz * 1000ull + m.bwHz / 2 <= 2483500000ull;
}
// One packet of `bytes` (header and body, the radio's CRC not counted).
uint32_t airtimeUs(const Modulation& m, size_t bytes);
// The lowest SNR the demodulator still decodes at this spreading factor.
float snrLimitDb(uint8_t sf);

}  // namespace air
