// Flash erased ahead of what is written in order (common/erase_ahead.h),
// on the base station's own partitions.
#include <stdio.h>
#include <string.h>

#include <vector>

#include "erase_ahead.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

namespace {

// A partition at base whose bytes from `from` to `limit` may be erased.
struct Flash {
    uint32_t base, from, limit;
    std::vector<uint8_t> erased;   // times, by sector
    int blocks = 0, sectors = 0;
    bool stray = false;            // outside from..limit, or a block that is not one
    bool fail = false;

    Flash(uint32_t b, uint32_t f, uint32_t l) : base(b), from(f), limit(l), erased(l / EraseAhead::kSector + 64) {}
    bool operator()(uint32_t at, uint32_t n, uint32_t* tookUs) {
        if (fail) return false;
        const bool block = n == EraseAhead::kBlock;
        if (at < from || at + n > limit || (!block && n != EraseAhead::kSector) || (base + at) % n) stray = true;
        for (uint32_t s = at / EraseAhead::kSector; s < (at + n) / EraseAhead::kSector; ++s) ++erased[s];
        ++(block ? blocks : sectors);
        *tookUs = block ? 150000 : 60000;
        return true;
    }
};

// Writes `total` bytes in pieces: every byte's sector erased once, before it.
void writeAll(Flash& f, EraseAhead& a, uint32_t total, uint32_t piece) {
    bool ok = true, ready = true;
    for (uint32_t done = 0; done < total;) {
        const uint32_t n = total - done < piece ? total - done : piece;
        ok = ok && a.to(f.from + done + n, [&](uint32_t at, uint32_t len, uint32_t* us) { return f(at, len, us); });
        for (uint32_t at = f.from + done; at < f.from + done + n; ++at) ready = ready && f.erased[at / EraseAhead::kSector] == 1;
        done += n;
    }
    bool once = true;
    for (uint8_t n : f.erased) once = once && n <= 1;
    CHECK(ok);
    CHECK(ready);
    CHECK(once);
    CHECK(!f.stray);
}

}  // namespace

int main() {
    // The other app slot, its first block erased by esp_ota_begin().
    for (uint32_t base : {0x10000u, 0x150000u})
        for (uint32_t piece : {1436u, 4096u, 5000u}) {
            Flash f(base, 0x10000, 0x140000);
            EraseAhead a;
            a.begin(f.base, f.from, f.limit);
            writeAll(f, a, 1260000 - 0x10000, piece);
            CHECK(f.blocks == 19 && f.sectors == 0);
            CHECK(a.longestMs() == 150);
        }
    // The package's place: 15 sectors to the first block, then blocks up to
    // where the voice pack begins, and not a byte into it.
    {
        Flash f(0x290000, 0x1000, 0x100000);
        EraseAhead a;
        a.begin(f.base, f.from, f.limit);
        writeAll(f, a, 0x100000 - 0x1000, 1436);
        CHECK(f.sectors == 15 && f.blocks == 15);
        auto erase = [&](uint32_t at, uint32_t n, uint32_t* us) { return f(at, n, us); };
        CHECK(!a.to(0x100001, erase));
        CHECK(f.sectors == 15 && f.blocks == 15);
    }
    // Only sectors in a small package, and where the end leaves no whole block.
    {
        Flash f(0x290000, 0x1000, 0x100000);
        EraseAhead a;
        a.begin(f.base, f.from, f.limit);
        writeAll(f, a, 9000, 1436);
        CHECK(f.sectors == 3 && f.blocks == 0);
        CHECK(a.longestMs() == 60);
    }
    {
        Flash f(0x10000, 0, 0x1F000);
        EraseAhead a;
        a.begin(f.base, f.from, f.limit);
        writeAll(f, a, 0x1F000, 1436);
        CHECK(f.blocks == 1 && f.sectors == 15);
    }
    // Blocks lie by the flash's addresses, not by the partition's.
    {
        Flash f(0x18000, 0, 0x40000);
        EraseAhead a;
        a.begin(f.base, f.from, f.limit);
        writeAll(f, a, 0x40000, 1436);
        CHECK(f.sectors == 16 && f.blocks == 3);
    }
    // A flash error is said, and the same place is tried again.
    {
        Flash f(0x10000, 0, 0x140000);
        EraseAhead a;
        a.begin(f.base, f.from, f.limit);
        auto erase = [&](uint32_t at, uint32_t n, uint32_t* us) { return f(at, n, us); };
        f.fail = true;
        CHECK(!a.to(100, erase));
        f.fail = false;
        CHECK(a.to(100, erase) && f.erased[0] == 1);
        // Begun anew, the longest time is forgotten.
        a.begin(f.base, f.from, f.limit);
        CHECK(a.longestMs() == 0);
    }

    printf("test_erase_ahead: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
