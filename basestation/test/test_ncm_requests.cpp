// What the USB network adapter answers beside the driver (common/ncm_requests.cpp).
#include <stdio.h>
#include <string.h>

#include "ncm_requests.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using ncm::Requests;
using What = Requests::Answer;

static bool set(Requests& r, uint32_t size, uint16_t len) {
    const What a = r.setup(false, 0x86, len);
    if (a.what != What::Receive || a.len != len) return false;
    for (int i = 0; i < 4; ++i) a.data[i] = (uint8_t)(size >> 8 * i);
    return r.received();
}

int main() {
    // The packet filter: no data, only from the computer.
    Requests r(3200);
    CHECK(r.setup(false, 0x43, 0).what == What::Done);
    CHECK(r.setup(true, 0x43, 0).what == What::Refuse);
    CHECK(r.setup(false, 0x43, 2).what == What::Refuse);

    // The size, 4 or 8 bytes, and never more than the driver sends.
    What a = r.setup(true, 0x85, 8);
    const uint8_t whole[8] = {0x80, 0x0C};
    CHECK(a.what == What::Send && a.len == 8 && !memcmp(a.data, whole, 8));
    CHECK(r.setup(true, 0x85, 4).len == 4 && r.setup(true, 0x85, 64).len == 8);
    CHECK(r.setup(true, 0x85, 3).what == What::Refuse && r.setup(false, 0x85, 8).what == What::Refuse);
    CHECK(set(r, 16384, 4) && r.size() == 3200);
    CHECK(set(r, 0xFFFFFFFF, 8) && r.size() == 3200);
    CHECK(set(r, 2048, 8) && r.size() == 2048);
    a = r.setup(true, 0x85, 4);
    CHECK(a.data[0] == 0 && a.data[1] == 8);
    CHECK(!set(r, 2047, 4) && !set(r, 0, 8) && r.size() == 2048);
    CHECK(r.setup(true, 0x86, 4).what == What::Refuse && r.setup(false, 0x86, 0).what == What::Refuse &&
          r.setup(false, 0x86, 6).what == What::Refuse && r.setup(false, 0x86, 9).what == What::Refuse);
    r.reset();
    CHECK(r.size() == 3200);

    // The driver's own, and what neither knows.
    CHECK(r.setup(true, 0x80, 28).what == What::Pass && r.setup(false, 0x8A, 0).what == What::Pass);

    // The descriptors: only that byte changes.
    uint8_t d[] = {5, 0x24, 0x00, 0x10, 0x01, 13, 0x24, 0x0F, 5, 0, 0, 0, 0, 0xEA, 0x05, 0, 0, 0, 6, 0x24, 0x1A, 0, 1, 0, 7, 5, 0x81, 3, 64, 0, 50};
    uint8_t was[sizeof d];
    memcpy(was, d, sizeof d);
    CHECK(ncm::setCapabilities(d, sizeof d) && d[23] == 0x21);
    was[23] = 0x21;
    CHECK(!memcmp(d, was, sizeof d));
    CHECK(!ncm::setCapabilities(d, 18) && !ncm::setCapabilities(d, 23));
    uint8_t broken[] = {0, 0x24, 0x1A};
    CHECK(!ncm::setCapabilities(broken, sizeof broken));

    printf("test_ncm_requests: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
