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
