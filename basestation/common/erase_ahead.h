// Flash erased just ahead of data written in order: whole 64 kB blocks where
// they fit, which take little longer than one 4 kB sector, sectors before
// and after them, and nothing past the end. No ESP-IDF here:
// test/test_erase_ahead.cpp. station/src/erase_partition.h erases with it.
#pragma once

#include <stdint.h>

class EraseAhead {
public:
    static constexpr uint32_t kSector = 0x1000, kBlock = 0x10000;

    // base: where offset 0 lies in the flash, as blocks count from there.
    // Offsets from..limit are for the data, both at a sector's start.
    void begin(uint32_t base, uint32_t from, uint32_t limit) {
        base_ = base;
        at_ = from;
        limit_ = limit;
        longestUs_ = 0;
    }
    // Erases until everything before end is. erase(offset, bytes, &tookUs):
    // false on a flash error. False on that and past the limit.
    template <class Erase>
    bool to(uint32_t end, Erase erase) {
        if (end > limit_) return false;
        while (at_ < end) {
            const bool block = (base_ + at_) % kBlock == 0 && limit_ - at_ >= kBlock;
            const uint32_t n = block ? kBlock : kSector;
            uint32_t tookUs = 0;
            if (!erase(at_, n, &tookUs)) return false;
            if (tookUs > longestUs_) longestUs_ = tookUs;
            at_ += n;
        }
        return true;
    }
    // The longest single erase: both cores stand still that long.
    uint32_t longestMs() const { return (longestUs_ + 500) / 1000; }

private:
    uint32_t base_ = 0, at_ = 0, limit_ = 0, longestUs_ = 0;
};
