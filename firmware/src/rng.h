// Random bytes nobody can guess, for keys and sessions (pairing.h, seal.h).
//
// esp_random() is only that while the chip has a source of noise running: its
// own radio, which the timer never uses for this, or the ADC, which power.cpp
// needs for itself. So one seed is taken at the start, while the ADC is free,
// and everything after comes from it: each time HKDF makes the next state and
// the bytes, so an earlier one cannot be worked out from a later.
//
// No ESP-IDF here: test/test_pairing.cpp; the base station builds it too.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace rng {
constexpr size_t kSeed = 32;
// Once, before the first fill(). The seed is the caller's to wipe.
void seed(const uint8_t (&from)[kSeed]);
// The seed from a source that runs: many reads of it hashed together, apart
// in time, so one that has just been turned on, or repeats itself, gives
// enough all the same. Takes about 20 ms.
constexpr unsigned kReads = 64;
constexpr uint32_t kApartUs = 300;
void gather(void (*read)(void* out, size_t n), void (*waitUs)(uint32_t));
bool seeded();
// From one task only. Before a seed it stops the program: no key is ever made
// of known bytes.
void fill(uint8_t* out, size_t n);
}  // namespace rng
