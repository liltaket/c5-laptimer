// What pairing needs of the chip (keeper.h): the settings storage, this
// timer's number, and the seed of its random numbers.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "keeper.h"

namespace pairesp {

// At the start, before anything sets up the ADC (rng.h).
void seedRandom();

// From the chip's own address: the same as long as it lives.
uint32_t timerId();

class Store : public pairing::Store {
public:
    // What is stored of one. n = 0: nothing.
    struct Loaded {
        uint8_t record[pairing::kRecordBytes] = {};
        size_t n = 0;
        char name[pairing::kOwnerBytes + 1] = "";
        bool kept = false;
        pairing::Keeper::Stored stored() const { return {record, n, name, kept}; }
        ~Loaded();
    };
    // A pair that cannot be read counts as damaged, size 1, and an owner as
    // kept: a timer does not open because its storage failed.
    void load(pairing::Slot slot, Loaded& out);
    bool save(pairing::Slot slot, const uint8_t* record, size_t n) override;
    bool saveName(pairing::Slot slot, const char* name) override;
    bool keep() override;
    bool move(const uint8_t* record, size_t n) override;
    bool erase(pairing::Slot slot) override;
};

// The settings were erased at some start, a pair with them, and none has
// been stored since (storage.cpp sets it).
bool erased();
void noteErased();

}  // namespace pairesp
