#include "rng.h"

#include <stdlib.h>
#include <string.h>

#include "third_party/monocypher/monocypher-ed25519.h"
#include "third_party/monocypher/monocypher.h"

namespace rng {
namespace {
uint8_t state[kSeed];
bool have;
}  // namespace

void seed(const uint8_t (&from)[kSeed]) {
    memcpy(state, from, sizeof state);
    have = true;
}

void gather(void (*read)(void* out, size_t n), void (*waitUs)(uint32_t)) {
    crypto_sha512_ctx all;
    crypto_sha512_init(&all);
    uint8_t part[kSeed], whole[64];
    for (unsigned i = 0; i < kReads; ++i) {
        waitUs(kApartUs);
        read(part, sizeof part);
        crypto_sha512_update(&all, part, sizeof part);
    }
    crypto_sha512_final(&all, whole);   // wipes all
    memcpy(part, whole, sizeof part);
    seed(part);
    crypto_wipe(part, sizeof part);
    crypto_wipe(whole, sizeof whole);
}

bool seeded() { return have; }

void fill(uint8_t* out, size_t n) {
    if (!have) abort();
    static const char kInfo[] = "c5 random";
    while (n) {
        uint8_t made[64];
        crypto_sha512_hkdf_expand(made, sizeof made, state, sizeof state, (const uint8_t*)kInfo, sizeof kInfo - 1);
        memcpy(state, made, sizeof state);
        const size_t now = n < sizeof made - sizeof state ? n : sizeof made - sizeof state;
        memcpy(out, made + sizeof state, now);
        crypto_wipe(made, sizeof made);
        out += now, n -= now;
    }
}
}  // namespace rng
