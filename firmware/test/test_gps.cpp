// The GPS data model (src/gps_nmea.cpp): NMEA checksums and fields, bad
// lines, the snapshot, and the timer clock against the time pulse.
#include <stdio.h>
#include <string.h>

#include <string>

#include "gps_nmea.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static constexpr int64_t kS = 1000000;

// "$" + body + "*HH" with the right checksum.
static std::string sentence(const char* body) {
    unsigned x = 0;
    for (const char* p = body; *p; ++p) x ^= (unsigned char)*p;
    char tail[8];
    snprintf(tail, sizeof tail, "*%02X", x);
    return std::string("$") + body + tail;
}

static void feed(nmea::Receiver& r, const std::string& line, int64_t nowUs) {
    std::string s = line + "\r\n";
    r.feed((const uint8_t*)s.data(), s.size(), nowUs);
}

static void checksumsAndFields() {
    CHECK(nmea::checksumOk("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47"));
    CHECK(!nmea::checksumOk("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*48"));
    CHECK(!nmea::checksumOk("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*4"));
    CHECK(!nmea::checksumOk("$GPGGA,123519*47X"));
    CHECK(!nmea::checksumOk("GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47"));
    CHECK(!nmea::checksumOk("$GPGGA,no star"));
    CHECK(!nmea::checksumOk("$*zz"));
    CHECK(!nmea::checksumOk(""));

    const char* l = "$GNRMC,a,b,,d";
    CHECK(!strncmp(nmea::field(l, 1), "a,", 2));
    CHECK(*nmea::field(l, 3) == ',');
    CHECK(!strcmp(nmea::field(l, 4), "d"));
    CHECK(nmea::field(l, 5) == nullptr);

    nmea::Gga g;
    CHECK(nmea::parseGga("$GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47", g));
    CHECK(g.quality == 1 && g.used == 8);
    CHECK(nmea::parseGga("$GNGGA,,,,,,0,00,99.99,,,,,,*56", g) && g.quality == 0 && g.used == 0);
    CHECK(!nmea::parseGga("$GNGGA,1,2,3*00", g));        // too few fields
    CHECK(!nmea::parseGga("$GNRMC,,V,,,,,,,,,,N*4D", g));

    nmea::Rmc r;
    CHECK(nmea::parseRmc("$GNRMC,201155.00,A,5920.000,N,01803.000,E,0.01,,191226,,,A*00", r));
    CHECK(r.valid && r.haveTime && r.haveDate && r.centis == 0);
    CHECK(r.hour == 20 && r.minute == 11 && r.second == 55 && r.year == 2026 && r.month == 12 && r.day == 19);
    CHECK(r.epochS() == 1797711115LL);   // date -u -d 2026-12-19T20:11:55 +%s
    CHECK(nmea::parseRmc("$GNRMC,201155.50,V,,,,,,,191226,,,N*00", r));
    CHECK(!r.valid && r.centis == 50);
    CHECK(nmea::parseRmc("$GNRMC,,V,,,,,,,,,,N*4D", r) && !r.haveTime && !r.haveDate);
    CHECK(nmea::parseRmc("$GNRMC,99x155.00,A,,,,,,,321326,,,N*00", r) && !r.haveTime && !r.haveDate);
    CHECK(nmea::daysFromCivil(1970, 1, 1) == 0 && nmea::daysFromCivil(2000, 3, 1) == 11017);

    int num = 0, view = 0;
    CHECK(nmea::parseGsv("$GPGSV,3,1,11,03,03,111,00*74", &num, &view) && num == 1 && view == 11);
    CHECK(!nmea::parseGsv("$GPGSV,3,,,*00", &num, &view));
}

static void receiverSnapshot() {
    nmea::Receiver rx;
    hw::Gps s;
    rx.snapshot(5 * kS, s);
    CHECK(!s.fix && s.utc[0] == 0 && !s.nmeaAgeMs.known && !s.ppsAgeMs.known && !s.ppm.known && s.pps == 0);

    // Indoors, no fix: GSV in view, an empty RMC.
    int64_t t = 10 * kS;
    feed(rx, sentence("GNRMC,,V,,,,,,,,,,N"), t);
    feed(rx, sentence("GPGSV,2,1,05,01,,,"), t);
    feed(rx, sentence("GPGSV,2,2,05,02,,,"), t);
    feed(rx, sentence("GLGSV,1,1,03,70,,,"), t);
    feed(rx, sentence("GNGGA,,,,,,0,00,99.99,,,,,,"), t);
    feed(rx, sentence("GNRMC,,V,,,,,,,,,,N"), t + kS);   // the next cycle publishes the sum
    rx.snapshot(t + kS + 100000, s);
    CHECK(!s.fix && s.sats == 0 && s.inView == 8 && s.utc[0] == 0);
    CHECK(s.nmeaAgeMs.known && s.nmeaAgeMs.value == 100);
    CHECK(rx.sentences() == 6 && rx.bad() == 0);

    // Bad lines are counted and change nothing.
    feed(rx, "$GNGGA,1,2,3*00", t);                                        // checksum
    feed(rx, "garbage", t);                                                // no '$'
    feed(rx, "$GNGGA" + std::string(200, 'x'), t);                         // too long
    feed(rx, sentence("GNGGA,,,,,,1,07,1.0,,,,,,").substr(0, 20) + sentence("GNTXT,x"), t);   // cut off
    CHECK(rx.bad() == 4 && rx.sentences() == 7);
    rx.snapshot(t + kS + 100000, s);
    CHECK(s.sats == 0);

    // Split across reads.
    std::string gga = sentence("GNGGA,201155.00,5920.0,N,01803.0,E,1,07,1.0,10.0,M,20.0,M,,") + "\r\n";
    rx.feed((const uint8_t*)gga.data(), 10, t);
    rx.feed((const uint8_t*)gga.data() + 10, gga.size() - 10, t);
    feed(rx, sentence("GNRMC,201155.00,A,5920.0,N,01803.0,E,0.0,,191226,,,A"), t);
    rx.snapshot(t, s);
    CHECK(s.fix && s.sats == 7 && !strcmp(s.utc, "2026-12-19T20:11:55Z"));
    CHECK(!s.ppm.known);   // no pulses yet
}

static void ppsClock() {
    nmea::PpsClock c;
    int64_t u;
    float ppm;
    CHECK(!c.ppm(&ppm) && !c.toUtcUs(0, &u));

    // A timer 20 ppm fast: 1 000 020 us between pulses.
    const int64_t base = 5 * kS, step = kS + 20;
    const int64_t utc0 = 1797711115LL;
    c.setFix(true);
    for (int i = 0; i < 6; ++i) {
        c.pulse(base + i * step);
        if (i == 0) c.utcSecond(utc0, base + 300000);   // RMC 300 ms after the pulse names it
    }
    CHECK(c.ppm(&ppm) && ppm > 19.9f && ppm < 20.1f);
    int64_t last = base + 5 * step;
    CHECK(c.locked(last + 500000));
    CHECK(c.toUtcUs(last, &u) && u == (utc0 + 5) * kS);
    // Half a timer second later: 500 010 timer us is 500 000 real us.
    CHECK(c.toUtcUs(last + 500010, &u) && u == (utc0 + 5) * kS + 500000);
    // Just before the pulse maps to the previous second.
    CHECK(c.toUtcUs(last - 1000, &u) && u == (utc0 + 5) * kS - 1000);
    // Too long without a pulse: no mapping.
    CHECK(!c.toUtcUs(last + nmea::PpsClock::kHoldUs, &u));

    // A missed pulse is fine; the UTC second follows.
    c.pulse(last + 2 * step);
    CHECK(c.toUtcUs(last + 2 * step, &u) && u == (utc0 + 7) * kS);
    // An RMC that names the second again agrees with it.
    c.utcSecond(utc0 + 7, last + 2 * step + 200000);
    CHECK(c.toUtcUs(last + 2 * step, &u) && u == (utc0 + 7) * kS);

    // A pulse at the wrong time (noise) unlocks until enough good ones.
    int64_t p = last + 2 * step;
    c.pulse(p + 400000);
    CHECK(!c.locked(p + 400000) && !c.ppm(&ppm));
    p += 400000;
    for (int i = 1; i <= 4; ++i) c.pulse(p + i * step);
    CHECK(c.ppm(&ppm));
    CHECK(!c.locked(p + 4 * step));   // no RMC since: which second is unknown
    c.utcSecond(utc0 + 12, p + 4 * step + 100000);
    CHECK(c.locked(p + 4 * step + 100000));

    // Losing the fix unlocks.
    c.setFix(false);
    CHECK(!c.toUtcUs(p + 4 * step, &u));
    c.setFix(true);
    CHECK(!c.locked(p + 4 * step));   // needs the next RMC
    // An RMC long after the last pulse does not anchor.
    c.utcSecond(utc0 + 20, p + 4 * step + 1500000);
    CHECK(!c.locked(p + 4 * step + 1500000));
}

static void receiverWithPulses() {
    nmea::Receiver rx;
    int64_t t = 100 * kS;
    std::string gga = sentence("GNGGA,201155.00,5920.0,N,01803.0,E,1,09,1.0,10.0,M,20.0,M,,");
    for (int i = 0; i < 6; ++i) {
        int64_t pulse = t + i * (kS - 5);   // 5 ppm slow
        rx.pulses((uint32_t)(i + 1), pulse);
        rx.pulses((uint32_t)(i + 1), pulse);   // polled again before the next pulse: no change
        char body[80];
        snprintf(body, sizeof body, "GNRMC,2011%02d.00,A,5920.0,N,01803.0,E,0.0,,191226,,,A", 55 + i);
        feed(rx, sentence(body), pulse + 100000);
        feed(rx, gga, pulse + 150000);
    }
    hw::Gps s;
    int64_t last = t + 5 * (kS - 5);
    rx.snapshot(last + 250000, s);
    CHECK(s.fix && s.sats == 9 && s.pps == 6);
    CHECK(s.ppsAgeMs.known && s.ppsAgeMs.value == 250);
    CHECK(s.ppm.known && s.ppm.value < -4.9f && s.ppm.value > -5.1f);
    int64_t u;
    CHECK(rx.clock().toUtcUs(last, &u) && u == (1797711115LL + 5) * kS);
}

int main() {
    checksumsAndFields();
    receiverSnapshot();
    ppsClock();
    receiverWithPulses();
    printf("test_gps: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
