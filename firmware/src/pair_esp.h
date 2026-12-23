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
    // Its size; 0: there is none. One that cannot be read counts as damaged,
    // size 1: a timer does not open because its storage failed.
    size_t load(uint8_t (&record)[pairing::kRecordBytes]);
    // The owner's name, or "".
    void loadOwner(char (&name)[pairing::kOwnerBytes + 1]);
    bool save(const uint8_t* record, size_t n) override;
    bool saveOwner(const char* name) override;
    bool erase() override;
};

// The power came on, and not only the program started again.
bool poweredOn();

// The settings were erased at some start, a pair with them, and none has
// been stored since (storage.cpp sets it).
bool erased();
void noteErased();

}  // namespace pairesp
