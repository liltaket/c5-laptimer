// A flash for the lap tests that behaves as one: a write only clears bits,
// an erase sets a whole block. The power can go at any byte of either.
#pragma once

#include <string.h>

#include <vector>

#include "lap_store.h"

struct PowerCut {};

struct FakeFlash : laps::Flash {
    std::vector<uint8_t> bytes;
    unsigned writes = 0, erases = 0, reads = 0;
    bool outside = false;
    long cutAfter = -1;            // bytes written or erased until the power goes, -1: never
    unsigned refuse = 0;           // this many writes fail
    uint32_t stuckAt = ~0u;        // a byte that cannot be cleared
    bool eraseFails = false, readFails = false;
    unsigned readsLeft = ~0u;      // so many go well, the rest fail
    uint32_t dirtyAt = ~0u;        // a byte that an erase leaves cleared

    explicit FakeFlash(unsigned blocks, uint8_t with = 0xFF) : bytes(blocks * laps::kBlock, with) {}
    bool in(uint32_t at, size_t n) {
        if (at <= bytes.size() && n <= bytes.size() - at) return true;
        outside = true;
        return false;
    }
    void one() {
        if (cutAfter == 0) throw PowerCut();
        if (cutAfter > 0) --cutAfter;
    }
    uint32_t size() const override { return (uint32_t)bytes.size(); }
    bool read(uint32_t at, void* out, size_t n) override {
        ++reads;
        if (!in(at, n) || readFails || !readsLeft) return false;
        if (readsLeft != ~0u) --readsLeft;
        memcpy(out, &bytes[at], n);
        return true;
    }
    bool write(uint32_t at, const void* p, size_t n) override {
        ++writes;
        if (!in(at, n)) return false;
        if (refuse) return --refuse, false;
        for (size_t i = 0; i < n; ++i) {
            one();
            if (at + i != stuckAt) bytes[at + i] &= ((const uint8_t*)p)[i];
        }
        return true;
    }
    bool erase(uint32_t at) override {
        ++erases;
        if (at % laps::kBlock) return outside = true, false;
        if (!in(at, laps::kBlock) || eraseFails) return false;
        for (size_t i = 0; i < laps::kBlock; ++i) one(), bytes[at + i] = at + i == dirtyAt ? 0x7F : 0xFF;
        return true;
    }
};
