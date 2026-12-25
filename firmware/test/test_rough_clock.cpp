// PC test: the time of day over a hundred days, on a clock that drifts, with
// the GPS, time servers and pages coming and going, some of them wrong, and
// broken answers between. Random, from numbers that can be repeated:
//
//   test_rough_clock [runs] [first run]
//
// What must hold: the time held is never further off than it says itself,
// unless only a page with a wrong clock has been here; the GPS or a time server
// is never put aside for a page; every answer is whole; and the time server is
// asked again however long it was away, but never at a bad moment.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "flights.h"
#include "ntp_logic.h"
#include "wall_time.h"

static int checks = 0, fails = 0;
static void check(bool good, const char* what, int line) {
    ++checks;
    if (good) return;
    ++fails;
    printf("  FAIL %s (%s:%d)\n", what, __FILE__, line);
}
#define CHECK(c) check((c), #c, __LINE__)

namespace {

using flights::Random;
using walltime::From;
unsigned upTo(Random& r, unsigned n) { return (unsigned)(r.uniform() * n); }

constexpr int64_t kStart = 1798000000000LL;

void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (24 - 8 * i));
}
void putTime(uint8_t* p, int64_t us) {
    put32(p, (uint32_t)(us / 1000000 + 2208988800LL));
    put32(p + 4, (uint32_t)(((uint64_t)(us % 1000000) << 32) / 1000000));
}

struct World {
    Random r;
    double ppm;
    int64_t us = 0;   // of true time since the start
    explicit World(uint64_t seed) : r(seed), ppm(r.in(-38, 38)) {}
    int64_t localUs() const { return 3000000 + us + (int64_t)((double)us * ppm / 1e6); }
    int64_t utcUs() const { return kStart * 1000 + us; }
};

// A time server's answer, good or not, through the real reading of it.
bool server(World& w, ntp::Answer* a) {
    const uint64_t token = (uint64_t)upTo(w.r, 1u << 30) << 32 | upTo(w.r, 1u << 30);
    uint8_t q[ntp::kPacketBytes], p[ntp::kPacketBytes + 20] = {};
    ntp::ask(token, q);
    const int64_t sent = w.localUs();
    w.us += upTo(w.r, 400000);
    const int64_t in = w.utcUs() + (int64_t)w.r.in(-3000, 3000);
    w.us += upTo(w.r, 20000);
    const int64_t out = in + upTo(w.r, 20000);
    w.us += upTo(w.r, 400000);
    p[0] = 4 << 3 | 4, p[1] = 2;
    p[9] = 1;   // 4 ms of root dispersion
    memcpy(p + 24, q + 40, 8);
    putTime(p + 32, in), putTime(p + 40, out);
    size_t n = ntp::kPacketBytes + (w.r.uniform() < 0.1 ? 20 : 0);
    const double what = w.r.uniform();
    bool good = true;
    if (what < 0.1) p[24 + upTo(w.r, 8)] ^= (uint8_t)(1 + upTo(w.r, 255)), good = false;   // another's
    else if (what < 0.15) n = upTo(w.r, ntp::kPacketBytes), good = false;
    else if (what < 0.2) p[0] |= 0xC0, good = false;
    else if (what < 0.25) p[1] = 0, good = false;
    else if (what < 0.3)
        for (uint8_t& b : p) b = (uint8_t)upTo(w.r, 256), good = false;
    const bool did = ntp::read(p, n, token, sent, w.localUs(), a);
    if (!good) CHECK(!did);
    return did;
}

void run(uint64_t seed) {
    World w(seed);
    Random& r = w.r;
    walltime::Clock clock;
    ntp::Schedule asks;
    ntp::Held held;
    bool wrong = false;   // the time held is from a page with a wrong clock
    int64_t lastAsk = 0;
    uint32_t address = 0;
    const uint32_t id = 1 + upTo(r, 1u << 30);
    for (int i = 0; i < 6000 && fails <= 20; ++i) {
        // Seconds mostly, now and then hours or days.
        w.us += (int64_t)(r.uniform() < 0.9 ? r.in(0, 60e6) : r.uniform() < 0.9 ? r.in(0, 7200e6) : r.in(0, 6 * 86400e6));
        const int64_t now = w.localUs() / 1000;
        const From before = clock.from();
        const double what = r.uniform();
        if (what < 0.05) {
            const uint32_t error = 1 + upTo(r, 60);
            clock.gps(now, w.utcUs() / 1000 + (int64_t)r.in(-(double)error, (double)error), error + 2);
            CHECK(clock.from() == From::Gps);
            wrong = false;
        } else if (what < 0.08) {
            clock.gps(now, r.uniform() < 0.5 ? 315964800000LL + upTo(r, 1000000) : 4102444800001LL, 10);   // before it has the date
            CHECK(clock.from() == before);
        } else if (what < 0.5) {
            const bool busy = r.uniform() < 0.3;
            if (r.uniform() < 0.05) address = r.uniform() < 0.3 ? 0 : 1 + upTo(r, 3), lastAsk = w.localUs();
            const bool ask = asks.step(w.localUs(), address, busy);
            CHECK(!ask || (!busy && address));
            if (address && !busy && w.localUs() - lastAsk > ntp::kMaxPauseUs + ntp::kSettleUs) CHECK(ask);
            if (ask) {
                ntp::Answer a;
                const bool did = r.uniform() < 0.5 && server(w, &a);
                if (did) held.known = true, held.atUs = w.localUs(), held.utcUs = a.utcUs, held.errorMs = a.errorMs;
                asks.done(lastAsk = w.localUs(), did);
            }
        } else if (what < 0.7) {
            int64_t utc;
            uint32_t error;
            if (held.utc(w.localUs(), &utc, &error)) {
                CHECK(llabs(utc - w.utcUs() / 1000) <= (long long)error + 5);
                clock.ntp(now, utc, error);
                if (clock.from() == From::Ntp) wrong = false;
                CHECK(clock.from() != From::Page || !wrong);
            }
        } else {
            // A page: asked a while ago, with a clock that is right, or not at all.
            const bool lies = r.uniform() < 0.15;
            const uint32_t rtt = upTo(r, r.uniform() < 0.9 ? 300 : 2500), age = upTo(r, r.uniform() < 0.9 ? 2000 : 70000);
            const int64_t off = lies ? (int64_t)r.in(-4e9, 4e9) : (int64_t)(r.in(-195, 195) + r.in(-0.5, 0.5) * rtt);
            char form[200], out[256];
            snprintf(form, sizeof form, "run=%lu&now=%lld&utc=%lld&rtt=%lu&tz=%d%s", (unsigned long)(r.uniform() < 0.95 ? id : id + 1),
                     (long long)(now - age), (long long)(w.utcUs() / 1000 - age + off), (unsigned long)rtt, (int)r.in(-900, 900),
                     r.uniform() < 0.1 ? "&force=1" : "");
            if (r.uniform() < 0.1) form[upTo(r, (unsigned)strlen(form))] = "&=x-9%"[upTo(r, 6)];
            const std::string sent = form;
            size_t len = 9999;
            int64_t was = 0, is = 0;
            const bool had = clock.utc(now, &was);
            const long long near = 3300ll + clock.errorMs(now);   // no clearly other time
            const int status = clock.api(r.uniform() < 0.9 ? "POST" : "GET", form, id, now, out, r.uniform() < 0.05 ? upTo(r, 60) : sizeof out, &len);
            CHECK(status == 200 || status == 400 || status == 409 || status == 500);
            CHECK(status == 500 ? !len : len < sizeof out && out[0] == '{' && out[len - 1] == '}');
            clock.utc(now, &is);
            if (before == From::Gps || before == From::Ntp) CHECK(clock.from() == before || (clock.from() == From::Page && llabs(is - was) <= near));
            if (status == 409) CHECK(is == was);
            // Changed letters can make another time of it, too.
            if (clock.from() == From::Page && (!had || is != was)) wrong = llabs(is - w.utcUs() / 1000) > (long long)clock.errorMs(now) + 5;
            if (!lies && clock.from() == From::Page && had && !wrong) CHECK(llabs(is - w.utcUs() / 1000) <= (long long)clock.errorMs(now) + 5);
        }
        int64_t utc;
        const int64_t at = w.localUs() / 1000;
        if (clock.utc(at, &utc) && !wrong) CHECK(llabs(utc - w.utcUs() / 1000) <= (long long)clock.errorMs(at) + 5);
        char line[120];
        clock.news(line, sizeof line);
        CHECK(!clock.news(line, sizeof line));
    }
}

}  // namespace

int main(int argc, char** argv) {
    const int n = argc > 1 ? atoi(argv[1]) : 100;
    const uint64_t first = argc > 2 ? strtoull(argv[2], nullptr, 10) : 1;
    for (int i = 0; i < n && fails <= 20; ++i) {
        const int was = fails;
        run(first + (uint64_t)i);
        if (fails != was) printf("  in run %llu\n", (unsigned long long)(first + (uint64_t)i));
    }
    printf("test_rough_clock: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
