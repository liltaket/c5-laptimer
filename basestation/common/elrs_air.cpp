#include "elrs_air.h"

#include <string.h>

namespace elrs {
namespace {

constexpr uint8_t kVersion = 4;   // of the protocol, mixed into the UID's numbers

constexpr uint8_t kCodeWords[16] = {0x00, 0x71, 0x62, 0x13, 0x54, 0x25, 0x36, 0x47,
                                    0x38, 0x49, 0x5A, 0x2B, 0x6C, 0x1D, 0x0E, 0x7F};

// For each 7-bit word the half byte whose code word is at most one bit away
// (every word has exactly one), and in bit 4 whether a bit was wrong.
struct Nearest {
    uint8_t of[128];
    constexpr Nearest() : of() {
        for (unsigned v = 0; v < 16; ++v) {
            of[kCodeWords[v]] = (uint8_t)v;
            for (unsigned b = 0; b < 7; ++b) of[kCodeWords[v] ^ (1u << b)] = (uint8_t)(v | 0x10);
        }
    }
};
constexpr Nearest kNearest;

// The check, half a byte at a time: a receiver waits for it with each packet.
struct CheckSteps {
    uint16_t of[16];
    constexpr CheckSteps() : of() {
        for (unsigned v = 0; v < 16; ++v) {
            unsigned crc = v << 10;
            for (int k = 0; k < 4; ++k) crc = crc & 0x2000 ? (crc << 1) ^ 0x2E57 : crc << 1;
            of[v] = (uint16_t)(crc & 0x3FFF);
        }
    }
};
constexpr CheckSteps kCheckSteps;

}  // namespace

const Rate* rateNumbered(uint8_t number) {
    for (const Rate* r : kRates) if (r->number == number) return r;
    return nullptr;
}

const Rate* rateNamed(const char* name) {
    for (const Rate* r : kRates) if (!strcmp(r->name, name)) return r;
    return nullptr;
}

Keys keysOf(const uint8_t uid[kUidBytes]) {
    Keys k;
    k.syncWord = (uint32_t)uid[2] << 24 | (uint32_t)uid[3] << 16 | (uint32_t)uid[4] << 8 | (uint8_t)(uid[5] ^ kVersion);
    k.checkStart = (uint16_t)((uid[4] << 8 | uid[5]) ^ kVersion << 8);
    k.invertIq = uid[5] & 1;
    return k;
}

void hopOrder(uint32_t syncWord, uint8_t out[kHops]) {
    for (unsigned i = 0; i < kHops; ++i) {
        unsigned k = i % kHopBlock;
        out[i] = (uint8_t)(k == 0 ? kSyncChannel : k == kSyncChannel ? 0 : k);
    }
    uint32_t state = syncWord;
    for (unsigned i = 0; i < kHops; ++i) {
        if (i % kHopBlock == 0) continue;
        state = (214013u * state + 2531011u) & 0x7FFFFFFFu;
        unsigned with = i - i % kHopBlock + 1 + (state >> 16) % (kHopBlock - 1);
        uint8_t t = out[i];
        out[i] = out[with];
        out[with] = t;
    }
}

uint16_t checkOf(const uint8_t packet[kPacket], uint16_t checkStart, uint8_t counter) {
    uint16_t crc = (checkStart ^ (typeOf(packet) == kSyncPacket ? 0 : counter)) & 0x3FFF;
    for (unsigned i = 0; i < kPacket - 1; ++i) {
        crc ^= (uint16_t)((i ? packet[i] : packet[i] & 3) << 6);   // its own six bits count as zeros
        for (int k = 0; k < 2; ++k) crc = (uint16_t)(((crc << 4) & 0x3FFF) ^ kCheckSteps.of[crc >> 10]);
    }
    return crc;
}

bool checked(const uint8_t packet[kPacket], uint16_t checkStart, uint8_t counter) {
    return checkOf(packet, checkStart, counter) == ((packet[0] >> 2) << 8 | packet[7]);
}

bool readSync(const uint8_t packet[kPacket], const uint8_t uid[kUidBytes], uint16_t checkStart, Sync* out) {
    if (typeOf(packet) != kSyncPacket || !checked(packet, checkStart, 0)) return false;
    // The lowest six bits of UID byte 6 may carry the model's number.
    if (packet[5] != uid[4] || (packet[6] ^ uid[5]) & 0xC0) return false;
    if (packet[1] >= kHops) return false;
    uint8_t how = packet[4], ratio = how >> 1 & 7;
    if (how & 0x80) return false;   // a switch mode with another packet layout
    out->hop = packet[1];
    out->counter = packet[2];
    out->rate = packet[3];
    out->switches = how & 1;
    out->silentEvery = ratio ? (uint8_t)(256u >> ratio) : 0;
    return true;
}

void readSticks(const uint8_t content[6], uint8_t counter, uint8_t switches, uint16_t channels[kControls]) {
    uint64_t bits = 0;
    for (int i = 4; i >= 0; --i) bits = bits << 8 | content[i];
    for (unsigned c = 0; c < kSticks; ++c, bits >>= 10)
        channels[c] = (uint16_t)(172 + ((uint32_t)(bits & 1023) * 1639 * 2 + 1023) / (2 * 1023));
    uint8_t last = content[5], v = last & 0x3F;
    channels[4] = last & 0x80 ? 1792 : 191;
    if (switches == 0) {
        unsigned i = ((counter & 7) + (counter >> 3 & 1)) & 7;
        if (i < 7) channels[5 + i] = (uint16_t)(191 + v * 1601 / 63);
        return;
    }
    unsigned which = v >> 3;
    if (which >= 6) {
        channels[11] = (uint16_t)(191 + (v & 15) * 1601 / 15);
        return;
    }
    static const uint16_t kPlaces[8] = {191, 631, 871, 1111, 1351, 1792, 992, 992};
    channels[5 + which] = kPlaces[v & 7];
}

void encodeK1000(const uint8_t packet[kPacket], uint8_t coded[kCoded]) {
    memset(coded, 0, kCoded);
    for (unsigned w = 0; w < 2 * kPacket; ++w) {
        uint8_t code = kCodeWords[packet[w / 2] >> (w % 2 * 4) & 15];
        for (unsigned bit = 0; bit < 7; ++bit)
            if (code >> bit & 1) coded[2 * bit + w / 8] |= (uint8_t)(1u << w % 8);
    }
}

unsigned decodeK1000(const uint8_t coded[kCoded], uint8_t packet[kPacket]) {
    unsigned righted = 0;
    memset(packet, 0, kPacket);
    for (unsigned w = 0; w < 2 * kPacket; ++w) {
        uint8_t word = 0;
        for (unsigned bit = 0; bit < 7; ++bit) word |= (uint8_t)((coded[2 * bit + w / 8] >> w % 8 & 1) << bit);
        uint8_t v = kNearest.of[word];
        packet[w / 2] |= (uint8_t)((v & 15) << (w % 2 * 4));
        righted += v >> 4;
    }
    return righted;
}

}  // namespace elrs
