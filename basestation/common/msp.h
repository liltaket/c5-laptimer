// MSP v2, one packet after another in a message: '$' 'X' '<', a zero, the
// function and the payload's length in two bytes each, low byte first, the
// payload, and a CRC-8 (DVB-S2) of all after the '<'.
// goggles.cpp still has a writer of its own.
// No Arduino here: test/test_radio_ear.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace msp {

constexpr size_t kHead = 8, kAround = kHead + 1;   // all but the payload

inline uint8_t crc(const uint8_t* p, size_t n) {
    uint8_t c = 0;
    for (; n; --n) {
        c ^= *p++;
        for (int i = 0; i < 8; ++i) c = (uint8_t)(c & 0x80 ? (c << 1) ^ 0xD5 : c << 1);
    }
    return c;
}

// Writes one packet. Returns its size, 0 if it does not fit.
inline size_t put(uint16_t function, const uint8_t* payload, size_t n, uint8_t* out, size_t cap) {
    if (n > 0xFFFF || cap < kAround || n > cap - kAround) return 0;
    const uint8_t head[kHead] = {'$', 'X', '<', 0, (uint8_t)function, (uint8_t)(function >> 8), (uint8_t)n, (uint8_t)(n >> 8)};
    memcpy(out, head, kHead);
    if (n) memcpy(out + kHead, payload, n);
    out[kHead + n] = crc(out + 3, kHead - 3 + n);
    return kAround + n;
}

struct Packet {
    uint16_t function;
    const uint8_t* payload;
    size_t n;
};

// Reads the packet p begins with. Returns its size, 0 if it is not a whole
// and undamaged one.
inline size_t take(const uint8_t* p, size_t n, Packet* out) {
    if (n < kAround || p[0] != '$' || p[1] != 'X' || p[2] != '<' || p[3]) return 0;
    size_t len = (size_t)(p[6] | p[7] << 8);
    if (len > n - kAround || crc(p + 3, kHead - 3 + len) != p[kHead + len]) return 0;
    *out = {(uint16_t)(p[4] | p[5] << 8), p + kHead, len};
    return kAround + len;
}

}  // namespace msp
