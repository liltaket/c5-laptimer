#include "radio_ear.h"

#include <string.h>

#include "msp.h"

namespace radioEar {
namespace {

// The frame, as ESP-IDF's guide to ESP-NOW describes it: 24 bytes of header
// (kind, duration, receiver, sender, broadcast, order), the category, whose
// format it is, 4 random bytes, and elements with the data.
constexpr size_t kTo = 4, kFrom = 10, kOrder = 22, kCategory = 24, kMaker = 25, kElement = 32;
constexpr uint8_t kAction = 0xD0, kVendor = 127, kVendorElement = 221, kEspNow = 4;
constexpr uint8_t kEspressif[3] = {0x18, 0xFE, 0x34};
constexpr uint8_t kRetry = 0x08, kSealed = 0x40;
// An element: its kind, the length of what follows, whose, type, version, data.
constexpr size_t kWhose = 2, kType = 5, kVersion = 6, kData = 7, kInLength = kData - 2;
constexpr uint8_t kMoreData = 0x10;

}  // namespace

What read(const uint8_t* f, size_t n, Heard* out) {
    if (n < kElement || f[0] != kAction || f[kCategory] != kVendor || memcmp(f + kMaker, kEspressif, sizeof kEspressif)) return What::NotEspNow;
    *out = {};
    memcpy(out->from, f + kFrom, sizeof out->from);
    out->order = (uint16_t)(f[kOrder] | f[kOrder + 1] << 8);
    out->again = f[1] & kRetry;
    // Sealed ones, and those to somebody else than the sender's own UID.
    if (f[1] & kSealed || memcmp(f + kTo, f + kFrom, 6) || f[kFrom] & 1) return What::Other;

    const uint8_t* e = f + kElement;
    n -= kElement;
    if (n < kData || e[0] != kVendorElement || e[1] < kInLength || (size_t)e[1] + 2 != n || memcmp(e + kWhose, kEspressif, sizeof kEspressif) ||
        e[kType] != kEspNow || e[kVersion] & kMoreData)
        return What::Damaged;
    const uint8_t* p = e + kData;
    n -= kData;
    if (!n) return What::Damaged;
    bool told = false;
    while (n) {
        msp::Packet packet;
        size_t size = msp::take(p, n, &packet);
        if (!size) return What::Damaged;
        if (packet.function == kSetChannel) {
            // A number of two bytes. One above the channels, as a frequency is, must not look like a channel.
            if (told || packet.n < 2 || packet.payload[1] || packet.payload[0] >= kChannels) return What::Damaged;
            told = true;
            out->channel = packet.payload[0];
        }
        p += size;
        n -= size;
    }
    return told ? What::Channel : What::Other;
}

}  // namespace radioEar
