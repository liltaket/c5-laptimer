// The time of day from a time server (src/ntp_logic.cpp).
#include <stdio.h>
#include <string.h>

#include <initializer_list>

#include "ntp_logic.h"

using namespace ntp;

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static constexpr uint64_t kToken = 0x0123456789ABCDEFULL;
static constexpr int64_t kNoon = 1797940800000000LL;   // 2026-12-22 12:00 UTC, us
static uint8_t p[kPacketBytes];

static void put(int at, uint32_t v) { for (int i = 0; i < 4; ++i) p[at + i] = (uint8_t)(v >> (24 - 8 * i)); }
static void putTime(int at, int64_t unixUs) {
    int64_t s = unixUs / 1000000 + 2208988800LL;
    put(at, (uint32_t)s);
    put(at + 4, (uint32_t)(((uint64_t)(unixUs % 1000000) << 32) / 1000000));
}
// A server's answer: the question came in at inUs and went out at outUs.
static void answer(int64_t inUs, int64_t outUs) {
    memset(p, 0, sizeof p);
    p[0] = 4 << 3 | 4;
    p[1] = 3;
    put(24, (uint32_t)(kToken >> 32));
    put(28, (uint32_t)kToken);
    putTime(32, inUs);
    putTime(40, outUs);
}
static bool near(int64_t a, int64_t b) { return a - b <= 2 && b - a <= 2; }

int main() {
    Answer a;
    {   // the question tells nothing but its token
        ask(kToken, p);
        CHECK(p[0] == 0x23);
        for (int i = 1; i < 40; ++i) CHECK(p[i] == 0);
        CHECK(p[40] == 0x01 && p[47] == 0xEF);
    }
    {   // 30 ms there, 4 ms on the server, 30 ms back
        answer(kNoon + 500000, kNoon + 504000);
        CHECK(read(p, sizeof p, kToken, 7000000, 7064000, &a) && near(a.utcUs, kNoon + 534000) && a.errorMs == 31);
        // How far off the server is counts too: a delay of 40 ms and a spread of 20 ms.
        put(4, 65536 * 40 / 1000 + 1);
        put(8, 65536 * 20 / 1000 + 1);
        CHECK(read(p, sizeof p, kToken, 7000000, 7064000, &a) && a.errorMs == 71);
        put(8, 65536);
        CHECK(!read(p, sizeof p, kToken, 7000000, 7064000, &a));   // a second: too much
        put(8, 0xFFFFFFFF);
        CHECK(!read(p, sizeof p, kToken, 7000000, 7064000, &a));
    }
    {   // what is no answer
        answer(kNoon, kNoon);
        CHECK(read(p, sizeof p, kToken, 0, 1000, &a) && read(p, sizeof p, kToken, 0, 1000, &a));
        CHECK(!read(p, sizeof p - 1, kToken, 0, 1000, &a) && !read(p, 0, kToken, 0, 1000, &a));
        CHECK(!read(p, sizeof p, kToken + 1, 0, 1000, &a));
        CHECK(!read(p, sizeof p, kToken, 0, 3000000, &a));      // 1.5 s each way
        CHECK(!read(p, sizeof p, kToken, 1000, 0, &a));
        for (int k = 0; k < 6; ++k) {
            answer(kNoon, kNoon);
            if (k == 0) p[0] = 4 << 3 | 3;                    // a question
            if (k == 1) p[0] |= 3 << 6;                         // its clock is not set
            if (k == 2) p[1] = 0;                               // leave it alone
            if (k == 3) p[1] = 16;                              // not set either
            if (k == 4) memset(p + 40, 0, 8);
            if (k == 5) putTime(40, kNoon - 1000);              // out before in
            CHECK(!read(p, sizeof p, kToken, 0, 1000, &a));
        }
        answer(kNoon, kNoon + 5000);                            // longer on the server than away
        CHECK(!read(p, sizeof p, kToken, 0, 1000, &a));
    }
    {   // the protocol's seconds start again on 2036-02-07 06:28:16 UTC
        const int64_t turn = 2085978496000000LL;
        for (int64_t t : {turn - 1000000, turn + 1000000}) {
            answer(t, t);
            CHECK(read(p, sizeof p, kToken, 0, 2000, &a) && near(a.utcUs, t + 1000));
        }
    }
    {   // when to ask
        Schedule s;
        const int64_t sec = 1000000;
        const uint32_t home = 0x0101A8C0, field = 0x0201A8C0;
        CHECK(!s.step(0, 0, false) && !s.step(100 * sec, 0, false));
        CHECK(!s.step(100 * sec, home, false) && !s.step(104 * sec, home, false) && s.step(105 * sec, home, false));
        CHECK(!s.step(200 * sec, home, false));                 // one at a time
        s.done(106 * sec, true);
        CHECK(!s.step(1905 * sec, home, false) && !s.step(1906 * sec, home, true) && s.step(1950 * sec, home, false));
        // No answer: after 1, 2, 4 ... minutes, at last an hour.
        int64_t now = 2000 * sec;
        for (int64_t pause : {60, 120, 240, 480, 960, 1920, 3600, 3600}) {
            s.done(now, false);
            CHECK(!s.step(now + pause * sec - 1, home, false) && s.step(now + pause * sec, home, false));
            now += pause * sec;
        }
        // Another network while it waits for an answer, then without one.
        CHECK(!s.step(now, field, false));
        s.done(now + sec, false);
        CHECK(!s.step(now + 60 * sec, field, false) && s.step(now + 61 * sec, field, false));
        s.done(now + 62 * sec, false);
        CHECK(!s.step(now + 63 * sec, 0, false) && !s.step(now + 9000 * sec, 0, false));
        CHECK(!s.step(now + 9000 * sec, field, false) && s.step(now + 9005 * sec, field, false));   // the cable is back
    }
    {   // held, and worse with time: 40 ppm is 144 ms an hour
        Held h;
        int64_t utc;
        uint32_t error;
        CHECK(!h.utc(5, &utc, &error));
        h.known = true, h.atUs = 1000000, h.utcUs = kNoon, h.errorMs = 20;
        CHECK(h.utc(1500000, &utc, &error) && utc == kNoon / 1000 + 500 && error == 20);
        CHECK(h.utc(3601000000LL, &utc, &error) && utc == kNoon / 1000 + 3600000 && error == 164);
        CHECK(h.utc(0, &utc, &error) && utc == kNoon / 1000 - 1000);
    }
    printf("test_ntp: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
