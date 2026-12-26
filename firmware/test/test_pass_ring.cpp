// The latest passes, for the page (src/pass_ring.h).
#include <stdio.h>

#include "pass_ring.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static constexpr unsigned kSize = 512, kRoom = 32;
static webui::Pass out[kRoom];
static uint32_t first, last;

// Pass number i, made so that one in another's place shows.
static webui::Pass made(uint32_t i) { return {i * 1000 + 7, (uint16_t)(i * 3), (uint8_t)(i % 8)}; }
static bool right(unsigned n) {
    for (unsigned i = 0; i < n; ++i) {
        const webui::Pass p = made(first + i);
        if (out[i].atMs != p.atMs || out[i].peak != p.peak || out[i].slot != p.slot) return false;
    }
    return true;
}

int main() {
    static webui::PassRing<kSize> r;
    CHECK(r.after(0, out, kRoom, &first, &last) == 0 && last == 0);
    CHECK(r.after(9, out, kRoom, &first, &last) == 0 && last == 0);   // a page from an earlier start
    r.add(made(1));
    CHECK(r.after(0, out, kRoom, &first, &last) == 1 && first == 1 && last == 1 && right(1));
    CHECK(r.after(1, out, kRoom, &first, &last) == 0 && last == 1);
    CHECK(r.after(2, out, kRoom, &first, &last) == 0 && last == 1);
    CHECK(r.after(0xFFFFFFFF, out, kRoom, &first, &last) == 0 && last == 1);
    // A page that asks after every few passes is told each one once, over
    // several times what there is room for.
    uint32_t told = 1;
    for (uint32_t i = 2; i <= 5 * kSize + 3; ++i) {
        r.add(made(i));
        if (i % 7) continue;
        const unsigned n = r.after(told, out, kRoom, &first, &last);
        CHECK(n == i - told && first == told + 1 && last == i && right(n));
        told = last;
    }
    // A new page: all that are left, a part at a time.
    const uint32_t newest = 5 * kSize + 3;
    unsigned all = 0;
    last = 0;
    for (unsigned n; (n = r.after(last, out, kRoom, &first, &last)) != 0; all += n) CHECK(first == newest - kSize + 1 + all && right(n));
    CHECK(all == kSize && last == newest);
    printf("test_pass_ring: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
