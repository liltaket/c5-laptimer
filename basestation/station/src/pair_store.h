// The base station's pairs, which of them is in use, its owner's name and
// whether it is its owner's timers only (common/pairs.h), in the settings storage. NVS itself and not Preferences,
// whose isKey() is false for a storage error too: a pair that cannot be read
// is damaged, not gone.
#pragma once

#include "pairs.h"

class PairStore : public base::Pairs::Keep {
public:
    // Also 1: there may be one, but the storage does not say.
    size_t load(unsigned place, uint8_t (&stored)[base::Pairs::kStored]) override;
    bool save(unsigned place, const uint8_t* stored, size_t n) override;
    uint8_t loadUse() override;
    bool saveUse(uint8_t place) override;
    void loadOwner(char (&name)[pairing::kOwnerBytes + 1]) override;
    bool saveOwner(const char* name) override;
    bool loadOnlyOwn() override;
    bool saveOnlyOwn(bool on) override;
};
