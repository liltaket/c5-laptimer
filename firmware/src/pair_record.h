// A pair as each end keeps it in its settings storage, and the channels.
// No ESP-IDF here: test/test_keeper.cpp; the base station builds it too.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "seal.h"
#include "sx1281.h"

namespace pairing {

// Channel 0 is everybody's: unpaired timers, searches, and updates, whose
// fast mode is too wide for the others. A pair has one of the rest, 600 kHz
// from the next. Where the band ends: lora_air.h.
constexpr unsigned kChannels = 4;
constexpr uint32_t khz(uint8_t channel) {
    return channel == 1 ? 2481400 : channel == 2 ? 2482600 : channel == 3 ? 2483200 : sx::kFrequencyHz / 1000;
}

static_assert(air::inBand(khz(0), air::Modulation{5, 1625000}), "an update's fast mode");
static_assert(air::inBand(khz(1), air::kModulation) && air::inBand(khz(2), air::kModulation) && air::inBand(khz(3), air::kModulation),
              "inside the band");

struct Record {
    seal::Pair pair;
    uint32_t id = 0;       // the timer's
    uint8_t channel = 0;
};
constexpr size_t kRecordBytes = 1 + 4 + 1 + 2 + seal::kKeyBytes + 4;
void write(const Record& r, uint8_t (&out)[kRecordBytes]);
// False if it is not one: damaged, or from newer firmware.
bool read(const uint8_t* in, size_t n, Record& out);

}  // namespace pairing
