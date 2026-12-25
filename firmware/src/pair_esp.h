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
    // What is stored of its owner. n = 0: nothing.
    struct Loaded {
        uint8_t record[pairing::kRecordBytes] = {};
        size_t n = 0;
        char name[pairing::kOwnerBytes + 1] = "";
        bool onlyOwn = false;
        pairing::Keeper::Stored stored() const { return {record, n, name, onlyOwn}; }
        ~Loaded();
    };
    // A pair that cannot be read counts as damaged, size 1: a timer does not
    // become anybody's because its storage failed. What older firmware stored
    // of a borrower, and that the owner is kept, goes.
    void load(Loaded& out);
    bool save(const uint8_t* record, size_t n) override;
    bool saveName(const char* name) override;
    bool move(const uint8_t* record, size_t n) override;
    bool saveOnlyOwn(bool on) override;
    bool erase() override;
};

// The settings were erased at some start, a pair with them, and none has
// been stored since (storage.cpp sets it).
bool erased();
void noteErased();

}  // namespace pairesp
