#include "ota_manifest.h"

#include <string.h>

namespace ota {
namespace {

constexpr uint8_t kMagic[4] = {'C', '5', 'U', '1'};

uint32_t u32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}
bool zero(const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (p[i]) return false;
    return true;
}

}  // namespace

bool decode(const uint8_t* in, size_t n, Manifest& out) {
    out = Manifest();
    if (n != kManifestBytes || memcmp(in, kMagic, 4) || !zero(in + 5, 3)) return false;
    if (in[4] != (uint8_t)Kind::Full && in[4] != (uint8_t)Kind::Delta) return false;
    out.kind = (Kind)in[4];
    out.imageSize = u32(in + 8);
    out.payloadSize = u32(in + 12);
    memcpy(out.imageHash, in + 16, kHashBytes);
    out.fromSize = u32(in + 48);
    memcpy(out.fromHash, in + 52, kHashBytes);
    memcpy(out.fromId, in + 84, kIdBytes);
    memcpy(out.id, in + 92, kIdBytes);
    memcpy(out.version, in + 100, kVersionBytes);
    out.version[kVersionBytes] = 0;
    memcpy(out.signature, in + kSignedBytes, kSignatureBytes);
    if (!out.imageSize || !out.payloadSize) return false;
    if (out.kind == Kind::Delta) return out.fromSize != 0;
    return !out.fromSize && zero(out.fromHash, kHashBytes) && zero(out.fromId, kIdBytes);
}

void encode(const Manifest& m, uint8_t (&out)[kManifestBytes]) {
    memset(out, 0, sizeof out);
    memcpy(out, kMagic, 4);
    out[4] = (uint8_t)m.kind;
    put32(out + 8, m.imageSize);
    put32(out + 12, m.payloadSize);
    memcpy(out + 16, m.imageHash, kHashBytes);
    put32(out + 48, m.fromSize);
    memcpy(out + 52, m.fromHash, kHashBytes);
    memcpy(out + 84, m.fromId, kIdBytes);
    memcpy(out + 92, m.id, kIdBytes);
    memcpy(out + 100, m.version, strnlen(m.version, kVersionBytes));
    memcpy(out + kSignedBytes, m.signature, kSignatureBytes);
}

bool verify(const uint8_t* raw, const uint8_t (&key)[kPublicKeyBytes]) {
    return crypto_ed25519_check(raw + kSignedBytes, key, raw, kSignedBytes) == 0;
}

void Hash::done(uint8_t (&out)[kHashBytes]) {
    uint8_t full[64];
    crypto_sha512_final(&ctx_, full);
    memcpy(out, full, kHashBytes);
}

}  // namespace ota
