// The base station's pair, the one a timer has not confirmed yet and the
// owner's name (common/pairs.h), in the settings storage. NVS itself and not
// Preferences, whose isKey() is false for a storage error too: a pair that
// cannot be read is damaged, not gone.
#pragma once

#include "pairs.h"

class PairStore : public base::Pairs::Keep {
public:
    // The record's size; 0: there is none; 1: there may be, but it cannot be read.
    size_t load(base::Pairs::Slot slot, uint8_t (&record)[pairing::kRecordBytes]);
    void loadOwner(char (&name)[pairing::kOwnerBytes + 1]);   // or ""
    bool save(base::Pairs::Slot slot, const uint8_t* record, size_t n) override;
    bool saveOwner(const char* name) override;
};
