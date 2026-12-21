// A firmware update for the timer over the gate link (ota_proto.h): what
// it is, what it applies to, and who made it. The base station sends it to
// the timer first (gate::kCmdOtaBegin); the timer takes nothing else until
// its Ed25519 signature checks against kPublicKey (ota_key.cpp), and keeps
// the new image only if its hash then matches.
//
//   0  "C5U1"
//   4  kind (Kind), then 3 reserved bytes (0)
//   8  image size (4)            the new app image, as firmware.bin
//   12 payload size (4)          what goes over the air (below)
//   16 image hash (32)           kHash of the image
//   48 from size (4)             Delta: the image it applies to; 0 otherwise
//   52 from hash (32)            Delta: kHash of that image; 0 otherwise
//   84 from id (8)               Delta: that image's ELF id (below)
//   92 id (8)                    the new image's ELF id
//   100 version (32)             the new image's version text, NUL padded
//   132 signature (64)           Ed25519 over bytes 0-131
//
// Payload: Full, the image as one zlib stream; Delta, one zlib stream of a
// detools sequential patch without compression (create_patch(...,
// compression='none')) from the image the timer runs to the new one. Both
// are made by firmware/tools/ota_package.py.
//
// kHash is the first 32 bytes of SHA-512. An ELF id is the first 8 bytes of
// esp_app_desc_t.app_elf_sha256, which the timer reads from its running
// image at no cost: the base station picks a delta by it, and the timer then
// checks the whole of its running image against the from hash.
//
// No ESP-IDF here: test/test_ota.cpp; the base station builds it too.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "third_party/monocypher/monocypher-ed25519.h"

namespace ota {

constexpr size_t kHashBytes = 32;
constexpr size_t kIdBytes = 8;
constexpr size_t kVersionBytes = 32;
constexpr size_t kSignatureBytes = 64;
constexpr size_t kPublicKeyBytes = 32;
constexpr size_t kSignedBytes = 132;
constexpr size_t kManifestBytes = kSignedBytes + kSignatureBytes;

enum class Kind : uint8_t { Full = 1, Delta = 2 };

struct Manifest {
    Kind kind = Kind::Full;
    uint32_t imageSize = 0, payloadSize = 0;
    uint8_t imageHash[kHashBytes] = {};
    uint32_t fromSize = 0;
    uint8_t fromHash[kHashBytes] = {};
    uint8_t fromId[kIdBytes] = {};
    uint8_t id[kIdBytes] = {};
    char version[kVersionBytes + 1] = {};
    uint8_t signature[kSignatureBytes] = {};
};

// The format only, not the signature. False for anything else (another
// version, an unknown kind, a delta without a from image).
bool decode(const uint8_t* in, size_t n, Manifest& out);
void encode(const Manifest& m, uint8_t (&out)[kManifestBytes]);   // signature as given
// The signature of raw (kManifestBytes as received) checks against key.
bool verify(const uint8_t* raw, const uint8_t (&key)[kPublicKeyBytes]);

// The key every update must be signed with: firmware/tools/ota_package.py
// keygen writes ota_key.cpp.
extern const uint8_t kPublicKey[kPublicKeyBytes];

// kHash, a piece at a time.
class Hash {
public:
    Hash() { crypto_sha512_init(&ctx_); }
    void add(const uint8_t* p, size_t n) { crypto_sha512_update(&ctx_, p, n); }
    void done(uint8_t (&out)[kHashBytes]);

private:
    crypto_sha512_ctx ctx_;
};

}  // namespace ota
