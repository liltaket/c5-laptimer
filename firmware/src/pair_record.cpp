#include "pair_record.h"

#include <string.h>

#include "third_party/monocypher/monocypher-ed25519.h"
#include "third_party/monocypher/monocypher.h"

namespace pairing {
namespace {
constexpr uint8_t kStored = 1;
constexpr size_t kSum = kRecordBytes - 4;
void sum(const uint8_t* record, uint8_t (&out)[4]) {
    uint8_t whole[64];
    crypto_sha512(whole, record, kSum);
    memcpy(out, whole, sizeof out);
    crypto_wipe(whole, sizeof whole);
}
}  // namespace

void write(const Record& r, uint8_t (&out)[kRecordBytes]) {
    uint8_t check[4];
    out[0] = kStored;
    for (int i = 0; i < 4; ++i) out[1 + i] = (uint8_t)(r.id >> 8 * i);
    out[5] = r.channel;
    out[6] = (uint8_t)r.pair.net, out[7] = (uint8_t)(r.pair.net >> 8);
    memcpy(out + 8, r.pair.key, seal::kKeyBytes);
    sum(out, check);
    memcpy(out + kSum, check, sizeof check);
}

bool read(const uint8_t* in, size_t n, Record& out) {
    uint8_t check[4];
    if (n != kRecordBytes || in[0] != kStored || in[5] >= kChannels) return false;
    sum(in, check);
    if (memcmp(check, in + kSum, sizeof check)) return false;
    out.id = in[1] | in[2] << 8 | (uint32_t)in[3] << 16 | (uint32_t)in[4] << 24;
    out.channel = in[5];
    out.pair.net = (uint16_t)(in[6] | in[7] << 8);
    memcpy(out.pair.key, in + 8, seal::kKeyBytes);
    return true;
}
}  // namespace pairing
