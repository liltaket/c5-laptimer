// The base station's number and what follows from it (common/dongle_number.cpp).
#include <stdio.h>
#include <string.h>

#include <initializer_list>

#include "dongle_number.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
static bool is(const char* a, const char* b) { return !strcmp(a, b); }

int main() {
    // Number 1 is what every base station was before there were numbers.
    const nr::Names one = nr::names(1);
    CHECK(nr::net(1) == 7 && is(one.address, "192.168.7.1") && is(one.host, "laptimer") && is(one.usb, "Lap timer - laptimer.local"));
    const nr::Names two = nr::names(2);
    CHECK(nr::net(2) == 72 && is(two.address, "192.168.72.1") && is(two.host, "laptimer-2") && is(two.usb, "Lap timer - laptimer-2.local"));

    // Whatever is stored, it has an address: its own, or that of number 1.
    for (uint32_t v = 0; v < 70000; ++v) {
        const uint8_t n = nr::numberFrom(v);
        if (n != (v >= 1 && v <= 9 ? v : 1)) ++fails;
    }
    CHECK(nr::numberFrom(0xFFFFFFFF) == 1 && nr::numberFrom(0) == 1 && nr::numberFrom(10) == 1);
    CHECK(is(nr::names(0).address, one.address) && is(nr::names(255).host, one.host));
    // No two the same.
    for (uint8_t a = 1; a <= nr::kNumbers; ++a)
        for (uint8_t b = 1; b < a; ++b) {
            const nr::Names x = nr::names(a), y = nr::names(b);
            CHECK(nr::net(a) != nr::net(b) && !is(x.address, y.address) && !is(x.host, y.host) && !is(x.usb, y.usb));
        }

    CHECK(nr::readNumber("number=1") == 1 && nr::readNumber("x=1&number=9") == 9);
    for (const char* bad : {"", "number", "number=", "number=0", "number=10", "number=-1", "number=2x", "number=257", "number=4294967298", "other=2"})
        CHECK(!nr::readNumber(bad));

    char out[1024];
    size_t n = nr::describe(2, false, nullptr, out, sizeof out);
    CHECK(n && n == strlen(out));
    CHECK(!strncmp(out, "{\"number\":2,\"address\":\"192.168.72.1\",\"name\":\"laptimer-2.local\",\"restarting\":false,\"refused\":null,"
                        "\"choices\":[{\"number\":1,\"address\":\"192.168.7.1\",\"name\":\"laptimer.local\"},{\"number\":2,", 150));
    CHECK(strstr(out, "{\"number\":9,\"address\":\"192.168.79.1\",\"name\":\"laptimer-9.local\"}]}"));
    CHECK(nr::describe(1, true, "a round is staged or runs: stop it first", out, sizeof out) &&
          strstr(out, "\"restarting\":true,\"refused\":\"a round is staged or runs: stop it first\","));
    CHECK(nr::describe(2, false, nullptr, out, n) == 0 && nr::describe(2, false, nullptr, out, n + 1) == n);   // too small: nothing, not half of it
    CHECK(nr::accepted(3, true, out, sizeof out) &&
          is(out, "{\"ok\":true,\"restarting\":true,\"number\":3,\"address\":\"192.168.73.1\",\"name\":\"laptimer-3.local\"}"));

    printf("test_dongle_number: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
