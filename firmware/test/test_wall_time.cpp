// The time of day from the GPS, a time server and pages (src/wall_time.cpp).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <initializer_list>

#include "wall_time.h"

using walltime::Clock;
using walltime::From;

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static constexpr int64_t kNoon = 1797940800000LL;   // 2026-12-22 12:00 UTC
static constexpr uint32_t kRun = 4220146488u;
static char out[256];

static int post(Clock& c, int64_t now, int64_t at, int64_t utc, int rtt = 20, int tz = 60, uint32_t run = kRun, bool force = false) {
    char form[160];
    snprintf(form, sizeof form, "run=%lu&now=%lld&utc=%lld&rtt=%d&tz=%d%s", (unsigned long)run, (long long)at, (long long)utc, rtt, tz,
             force ? "&force=1" : "");
    size_t n;
    int status = c.api("POST", form, kRun, now, out, sizeof out, &n);
    CHECK(n && n == strlen(out));
    return status;
}
static bool force(Clock& c, int64_t now, int64_t utc) { return post(c, now, now, utc, 20, 60, kRun, true) == 200; }
static bool quiet(Clock& c) {
    char t[96];
    return !c.news(t, sizeof t);
}
static bool says(Clock& c, const char* want) {
    char t[96];
    return c.news(t, sizeof t) && !strcmp(t, want) && quiet(c);
}
static bool is(const Clock& c, int64_t now, int64_t want) {
    int64_t t;
    return c.utc(now, &t) && t == want;
}

int main() {
    size_t n;
    {   // unknown until a source has it, and said so
        Clock c;
        int64_t t;
        int tz;
        CHECK(!c.utc(5000, &t) && c.from() == From::None && !c.zone(&tz) && quiet(c));
        CHECK(c.api("GET", "", kRun, 5000, out, sizeof out, &n) == 200);
        CHECK(!strcmp(out, "{\"run\":4220146488,\"now\":5000,\"utc\":null,\"from\":null,\"error_ms\":null,\"tz\":null}"));
        // A page's, however long its POST took. now runs on past 32 bits.
        int64_t late = 5000000000LL;
        CHECK(post(c, late + 900, late, kNoon, 30, -210) == 200 && is(c, late + 900, kNoon + 900) && c.from() == From::Page);
        CHECK(!strcmp(out, "{\"ok\":true,\"run\":4220146488,\"now\":5000000900,\"utc\":1797940800900,\"from\":\"page\",\"error_ms\":215,\"tz\":-210}"));
        CHECK(c.zone(&tz) && tz == -210 && quiet(c));
    }
    {   // what is not taken, and leaves nothing behind
        Clock c;
        CHECK(post(c, 5000, 5001, kNoon) == 400 && post(c, 65001, 5000, kNoon) == 400);
        CHECK(post(c, 5000, 5000, kNoon, 20, 60, kRun + 1) == 400 && strstr(out, "restarted"));
        CHECK(post(c, 5000, 5000, 1000) == 400 && post(c, 5000, 5000, 5000000000000LL) == 400);
        CHECK(post(c, 5000, 5000, kNoon, 2001) == 400 && post(c, 5000, 5000, kNoon, -1) == 400);
        CHECK(post(c, 5000, 5000, kNoon, 20, 841) == 400 && post(c, 5000, 5000, kNoon, 20, -841) == 400);
        for (const char* bad : {"", "now=1&utc=2&rtt=3&tz=4", "run=4220146488&now=5000&utc=x&rtt=1&tz=1", "run=4220146488&now=5000&utc=&rtt=1&tz=1"})
            CHECK(c.api("POST", bad, kRun, 5000, out, sizeof out, &n) == 400);
        // Numbers past what 64 bits hold, and at their very end.
        for (const char* bad : {"now=-9999999999999999999", "now=-9223372036854775808", "now=-1", "now=99999999999999999999"}) {
            char form[160];
            snprintf(form, sizeof form, "run=4220146488&%s&utc=1797940800000&rtt=20&tz=60", bad);
            CHECK(c.api("POST", form, kRun, 5000, out, sizeof out, &n) == 400);
        }
        int tz;
        for (const char* bad : {"tz=-9999999999999999999", "tz=-9223372036854775808", "tz=9223372036854775807"})
            CHECK(c.api("POST", bad, kRun, 5000, out, sizeof out, &n) == 400 && !c.zone(&tz));
        CHECK(c.api("PUT", "", kRun, 5000, out, sizeof out, &n) == 400);
        CHECK(c.from() == From::None);
        c.gps(5000, 0, 1);   // a GPS that does not know the date
        CHECK(c.from() == From::None);
        CHECK(c.api("GET", "", kRun, 5000, out, 20, &n) == 500 && n == 0);
    }
    {   // the better one is kept: a quick round trip over a slow one, until the clock has drifted
        Clock c;
        CHECK(post(c, 1000, 1000, kNoon, 10) == 200);
        CHECK(post(c, 2000, 2000, kNoon + 1300, 1000) == 200 && is(c, 2000, kNoon + 1000));
        CHECK(post(c, 3000, 3000, kNoon + 2050, 10) == 200 && is(c, 3000, kNoon + 2050));
        int64_t later = 3000 + 4 * 3600000LL;   // 14400 s: 576 ms
        CHECK(c.errorMs(later) == 205 + 576);
        CHECK(post(c, later, later, kNoon + 14402100, 1000) == 200 && is(c, later, kNoon + 14402100) && quiet(c));
    }
    {   // the GPS comes first, for as long as it is the better one after its lock is lost
        Clock c;
        CHECK(post(c, 1000, 1000, kNoon + 150) == 200);
        c.gps(2000, kNoon + 1000, 1);
        CHECK(is(c, 2000, kNoon + 1000) && c.from() == From::Gps && quiet(c));
        int64_t hour = 2000 + 3600000;
        CHECK(post(c, hour, hour, kNoon + 3601100) == 200 && is(c, hour, kNoon + 3601000) && c.from() == From::Gps);
        int64_t two = 2000 + 7200000;
        CHECK(post(c, two, two, kNoon + 7201100) == 200 && is(c, two, kNoon + 7201100) && c.from() == From::Page);
    }
    {   // a page with another time: refused after the GPS, noted once
        Clock c;
        c.gps(1000, kNoon, 1);
        CHECK(post(c, 1000, 1000, kNoon - 180000) == 409 && is(c, 1000, kNoon));
        CHECK(strstr(out, "\"refused\":true,\"off_ms\":-180000,\"error\":\"this device's clock is 180 s behind the GPS time\""));
        CHECK(says(c, "a page's clock is -180000 ms from the one held, refused"));
        CHECK(post(c, 601000, 601000, kNoon + 420000) == 409 && quiet(c));
        int tz;
        CHECK(!c.zone(&tz));
        CHECK(post(c, 601000, 601000, kNoon + 600000 + 1500) == 200 && is(c, 601000, kNoon + 600000));   // not clearly
        int64_t days = 1000 + 3 * 86400000LL;   // also long after the lock was lost
        CHECK(post(c, days, days, kNoon + 3 * 86400000LL + 3600000) == 409);
        CHECK(!force(c, days, kNoon + 3 * 86400000LL + 3600000) && c.from() == From::Gps);
        // The time zone alone, which a page sends also when the GPS has the time.
        CHECK(c.api("POST", "tz=120", kRun, days, out, sizeof out, &n) == 200 && c.zone(&tz) && tz == 120 && c.from() == From::Gps);
        CHECK(c.api("POST", "tz=900", kRun, days, out, sizeof out, &n) == 400 && c.zone(&tz) && tz == 120);
    }
    {   // two pages: the first one's time stands for a while, however often it comes back, then the other's is taken
        Clock c;
        CHECK(post(c, 1000, 1000, kNoon) == 200);
        CHECK(post(c, 2000, 2000, kNoon + 61000) == 409 && strstr(out, "60 s ahead of another device's"));
        CHECK(says(c, "a page's clock is +60000 ms from the one held, refused"));
        CHECK(post(c, 601000, 601000, kNoon + 600000) == 200);
        CHECK(post(c, 900000, 900000, kNoon + 959000) == 409 && quiet(c));
        CHECK(post(c, 901000, 901000, kNoon + 960000) == 200 && is(c, 901000, kNoon + 960000));
        CHECK(says(c, "a page's clock is +60000 ms from the one before, taken"));
        CHECK(post(c, 902000, 902000, kNoon + 901000) == 409 && !quiet(c));
        // The user says which: that one stands.
        CHECK(force(c, 903000, kNoon + 902000) && is(c, 903000, kNoon + 902000) && !quiet(c));
        CHECK(post(c, 90000000, 90000000, kNoon + 90059000) == 409 && is(c, 90000000, kNoon + 89999000));
        CHECK(force(c, 90000000, kNoon + 90059000) && is(c, 90000000, kNoon + 90059000) && !quiet(c));
        // and the GPS over all of them.
        c.gps(90000000, kNoon + 89999000, 1);
        CHECK(is(c, 90000000, kNoon + 89999000) && c.from() == From::Gps);
        CHECK(says(c, "the GPS is -60000 ms from what a page said"));
    }
    {   // a time server: over a page's as the better one, under the GPS
        Clock c;
        c.ntp(1000, 0, 30);
        CHECK(c.from() == From::None);
        CHECK(post(c, 1000, 1000, kNoon + 100) == 200);
        c.ntp(1000, kNoon, 30);
        CHECK(is(c, 1000, kNoon) && c.from() == From::Ntp && quiet(c));
        CHECK(c.api("GET", "", kRun, 1000, out, sizeof out, &n) == 200 && strstr(out, "\"from\":\"ntp\",\"error_ms\":30,"));
        CHECK(post(c, 2000, 2000, kNoon + 1100) == 200 && is(c, 2000, kNoon + 1000) && c.from() == From::Ntp);
        c.gps(3000, kNoon + 2005, 1);
        c.ntp(3000, kNoon + 2000, 30);
        CHECK(is(c, 3000, kNoon + 2005) && c.from() == From::Gps);
        // The lock is lost: the server's once it is the better one, 29 ms or 725 s later.
        c.ntp(720000, kNoon + 719000, 30);
        CHECK(is(c, 720000, kNoon + 719005) && c.from() == From::Gps);
        c.ntp(760000, kNoon + 759000, 30);
        CHECK(is(c, 760000, kNoon + 759000) && c.from() == From::Ntp && quiet(c));
    }
    {   // the server is silent for hours: a page takes over once, not back and forth
        Clock c;
        unsigned changes = 0;
        From last = From::Ntp;
        for (int64_t t = 0; t <= 6 * 3600000LL; t += 7000) {
            c.ntp(t, kNoon + t, 30 + (uint32_t)(t * walltime::kDriftPpm / 1000000));   // as ntp::utc() has it
            if (t % 70000 == 0) CHECK(post(c, t, t, kNoon + t + 100) == 200);
            if (c.from() != last) ++changes, last = c.from();
        }
        CHECK(changes == 1 && last == From::Page && quiet(c));
    }
    {   // a page with another time than the server: refused after it, corrected before it
        Clock c;
        c.ntp(1000, kNoon, 30);
        CHECK(post(c, 1000, 1000, kNoon - 180000) == 409 && strstr(out, "this device's clock is 180 s behind a time server's"));
        CHECK(!force(c, 1000, kNoon - 180000) && is(c, 1000, kNoon) && c.from() == From::Ntp && !quiet(c));
        Clock d;
        CHECK(force(d, 1000, kNoon - 180000));
        d.ntp(1000, kNoon, 900);   // worse than what a page claims, but the page is wrong
        CHECK(is(d, 1000, kNoon) && d.from() == From::Ntp);
        CHECK(says(d, "the time server is +180000 ms from what a page said"));
        d.gps(2000, kNoon + 11000, 1);
        CHECK(d.from() == From::Gps && says(d, "the GPS is +10000 ms from the time held"));
    }
    printf("test_wall_time: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
