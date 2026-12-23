// The GPS data model (src/gps_nmea.cpp): NMEA checksums and fields, bad
// lines, the snapshot, and the timer clock against the time pulse. The UBX
// frames and the receiver's start-up setup (src/gps_ubx.cpp).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "gps_nmea.h"
#include "gps_ubx.h"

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
    CHECK(g.havePosition && fabs(g.latDeg - (48 + 7.038 / 60)) < 1e-9 && fabs(g.lonDeg - (11 + 31.0 / 60)) < 1e-9);
    CHECK(nmea::parseGga("$GNGGA,,,,,,0,00,99.99,,,,,,*56", g) && g.quality == 0 && g.used == 0);
    CHECK(!g.havePosition);
    CHECK(nmea::parseGga("$GNGGA,1,3355.500,S,07037.800,W,1,05,1,,,,,,*00", g) && g.havePosition);
    CHECK(fabs(g.latDeg + 33.925) < 1e-9 && fabs(g.lonDeg + 70.63) < 1e-9);
    CHECK(nmea::parseGga("$GNGGA,1,4861.000,N,01131.000,E,1,05,1,,,,,,*00", g) && !g.havePosition);   // 61 min
    CHECK(nmea::parseGga("$GNGGA,1,4807.038,X,01131.000,E,1,05,1,,,,,,*00", g) && !g.havePosition);
    CHECK(nmea::parseGga("$GNGGA,1,4807.038,N,18100.000,E,1,05,1,,,,,,*00", g) && !g.havePosition);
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

    nmea::Gsv v;
    CHECK(nmea::parseGsv("$GPGSV,3,1,11,03,03,111,00*74", v) && v.number == 1 && v.inView == 11);
    CHECK(v.system == hw::kGps && v.signal == -1);   // NMEA 4.0: no signal field
    CHECK(!nmea::parseGsv("$GPGSV,3,,,*00", v));
    // The interface description's examples (UBX-21035062, 2.7.15).
    CHECK(nmea::parseGsv("$GPGSV,3,1,09,09,,,17,10,,,40,12,,,49,13,,,35,1*6F", v));
    CHECK(v.system == hw::kGps && v.number == 1 && v.inView == 9 && v.signal == 1);
    CHECK(nmea::parseGsv("$GPGSV,3,3,09,25,,,40,1*6E", v) && v.number == 3 && v.signal == 1);
    CHECK(nmea::parseGsv("$GPGSV,1,1,01,03,05,218,,0*59", v) && v.inView == 1 && v.signal == 0);
    CHECK(nmea::parseGsv("$GAGSV,1,1,00,2*76", v) && v.system == hw::kGalileo && v.inView == 0 && v.signal == 2);
    CHECK(nmea::parseGsv("$GBGSV,1,1,01,19,,,30,3", v) && v.system == hw::kBeidou && v.signal == 3);
    CHECK(nmea::parseGsv("$GQGSV,1,1,00,1", v) && v.system == hw::kQzss);
    CHECK(nmea::parseGsv("$GLGSV,1,1,00,1", v) && v.system == hw::kGlonass);
    CHECK(nmea::parseGsv("$GIGSV,1,1,00,1", v) && v.system == -1);

    int used = -1;
    CHECK(nmea::parseGsa("$GPGSA,A,3,23,29,07,08,09,18,26,28,,,,,1.94,1.18,1.54,1*0D", &used) && used == 8);
    CHECK(nmea::parseGsa("$GNGSA,A,1,,,,,,,,,,,,,99.99,99.99,99.99,1*33", &used) && used == 0);
    CHECK(!nmea::parseGsa("$GNGSA,A,3,01,02*00", &used));   // too few fields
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
    CHECK(!s.inView.known);   // before the cycle ends
    feed(rx, sentence("GNRMC,,V,,,,,,,,,,N"), t + kS);   // the next cycle publishes the sum
    rx.snapshot(t + kS + 100000, s);
    CHECK(!s.fix && s.sats == 0 && s.inView.known && s.inView.value == 8 && s.utc[0] == 0);
    CHECK(!s.latDeg.known && !s.lonDeg.known);
    CHECK(s.inViewBy[hw::kGps].value == 5 && s.inViewBy[hw::kGlonass].value == 3);
    CHECK(!s.inViewBy[hw::kGalileo].known && !s.inViewBy[hw::kBeidou].known && !s.inViewBy[hw::kQzss].known);
    CHECK(s.nmeaAgeMs.known && s.nmeaAgeMs.value == 100);
    CHECK(rx.sentences() == 6 && s.badSentences == 0);

    // Bad lines are counted and change nothing.
    feed(rx, "$GNGGA,1,2,3*00", t);                                        // checksum
    feed(rx, "garbage", t);                                                // no '$'
    feed(rx, "$GNGGA" + std::string(200, 'x'), t);                         // too long
    feed(rx, sentence("GNGGA,,,,,,1,07,1.0,,,,,,").substr(0, 20) + sentence("GNTXT,x"), t);   // cut off
    rx.snapshot(t + kS + 100000, s);
    CHECK(s.badSentences == 4 && rx.sentences() == 7);
    CHECK(s.sats == 0);
    rx.rateChanged();   // the garbage of a wrong baud rate is not counted
    rx.snapshot(t + kS + 100000, s);
    CHECK(s.badSentences == 0);

    // Split across reads.
    std::string gga = sentence("GNGGA,201155.00,5920.0,N,01803.0,E,1,07,1.0,10.0,M,20.0,M,,") + "\r\n";
    rx.feed((const uint8_t*)gga.data(), 10, t);
    rx.feed((const uint8_t*)gga.data() + 10, gga.size() - 10, t);
    feed(rx, sentence("GNRMC,201155.00,A,5920.0,N,01803.0,E,0.0,,191226,,,A"), t);
    rx.snapshot(t, s);
    CHECK(s.fix && s.sats == 7 && !strcmp(s.utc, "2026-12-19T20:11:55Z"));
    CHECK(s.latDeg.known && fabs(s.latDeg.value - (59 + 20.0 / 60)) < 1e-4);
    CHECK(s.lonDeg.known && fabs(s.lonDeg.value - (18 + 3.0 / 60)) < 1e-4);
    CHECK(!s.ppm.known);   // no pulses yet
    // The fix lost: the position is unknown, though GGA still names one.
    feed(rx, sentence("GNRMC,201156.00,V,5920.0,N,01803.0,E,0.0,,191226,,,N"), t);
    rx.snapshot(t, s);
    CHECK(!s.fix && !s.latDeg.known && !s.lonDeg.known);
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
    // Without a pulse it is held, by the drift it had, and less sure as it goes.
    using nmea::PpsClock;
    uint32_t error = 0;
    CHECK(c.toUtcUs(last, &u, &error) && error == 1);
    CHECK(!c.locked(last + PpsClock::kHoldUs));
    CHECK(c.toUtcUs(last + PpsClock::kHoldUs, &u, &error) && error == 1);
    const int64_t quarter = 900 * step;
    CHECK(c.toUtcUs(last + quarter, &u, &error) && error == 10);
    CHECK(u - (utc0 + 5 + 900) * kS >= -100 && u - (utc0 + 5 + 900) * kS <= 100);
    CHECK(c.toUtcUs(last + PpsClock::kKeepUs - 1, &u) && !c.toUtcUs(last + PpsClock::kKeepUs, &u));
    CHECK(!c.toUtcUs(last - PpsClock::kHoldUs, &u));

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

    // Losing the fix unlocks, and what was locked last is held.
    c.setFix(false);
    CHECK(!c.locked(p + 4 * step));
    CHECK(c.toUtcUs(p + 4 * step, &u) && u == (utc0 + 12) * kS);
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

// In view and used per fix cycle (RMC to RMC), as an M10 with four systems
// sends them (NMEA 4.11: one GSA per system, GSV sets per system and signal).
static void inViewCycles() {
    nmea::Receiver rx;
    hw::Gps s;
    int64_t t = 10 * kS;
    auto cycle = [&](int64_t at) { feed(rx, sentence("GNRMC,201155.00,A,5920.0,N,01803.0,E,0.0,,191226,,,A"), at); };
    cycle(t);
    feed(rx, sentence("GNGGA,201155.00,5920.0,N,01803.0,E,1,12,0.6,10.0,M,20.0,M,,"), t);
    feed(rx, sentence("GNGSA,A,3,01,02,03,04,05,06,07,08,,,,,1.0,0.6,0.8,1"), t);
    feed(rx, sentence("GNGSA,A,3,04,05,09,11,24,,,,,,,,1.0,0.6,0.8,3"), t);
    feed(rx, sentence("GNGSA,A,3,19,20,22,,,,,,,,,,1.0,0.6,0.8,4"), t);
    feed(rx, sentence("GNGSA,A,3,65,66,,,,,,,,,,,1.0,0.6,0.8,2"), t);
    feed(rx, sentence("GPGSV,3,1,10,01,,,40,02,,,41,03,,,42,04,,,43,1"), t);
    feed(rx, sentence("GPGSV,3,2,10,05,,,40,06,,,41,07,,,42,08,,,43,1"), t);
    feed(rx, sentence("GPGSV,3,3,10,09,,,40,10,,,41,1"), t);
    feed(rx, sentence("GPGSV,1,1,02,11,05,218,,12,03,100,,0"), t);   // in view, not tracked
    feed(rx, sentence("GAGSV,2,1,06,04,,,40,05,,,41,09,,,42,11,,,43,7"), t);
    feed(rx, sentence("GAGSV,2,2,06,24,,,40,25,,,41,7"), t);
    feed(rx, sentence("GBGSV,1,1,04,19,,,40,20,,,41,22,,,42,23,,,43,3"), t);
    feed(rx, sentence("GQGSV,1,1,01,02,,,30,1"), t);
    feed(rx, sentence("GQGSV,1,1,01,02,,,30,4"), t);   // the same satellite on L1S: not twice
    feed(rx, sentence("GLGSV,1,1,03,65,,,40,66,,,41,67,,,42,1"), t);
    rx.snapshot(t, s);
    CHECK(s.sats == 12 && !s.inView.known);   // GGA until a whole cycle

    cycle(t + kS);
    rx.snapshot(t + kS, s);
    CHECK(s.sats == 18);   // GSA: past GGA's 12
    CHECK(s.inView.known && s.inView.value == 12 + 6 + 4 + 1 + 3);
    CHECK(s.inViewBy[hw::kGps].value == 12 && s.inViewBy[hw::kGalileo].value == 6);
    CHECK(s.inViewBy[hw::kBeidou].value == 4 && s.inViewBy[hw::kQzss].value == 1);
    CHECK(s.inViewBy[hw::kGlonass].value == 3);

    // A second without GSV or GSA: unknown, not 0, and GGA again.
    feed(rx, sentence("GNGGA,201156.00,5920.0,N,01803.0,E,1,11,0.6,10.0,M,20.0,M,,"), t + kS);
    cycle(t + 2 * kS);
    rx.snapshot(t + 2 * kS, s);
    CHECK(!s.inView.known && s.sats == 11);
    for (int i = 0; i < hw::kGnssCount; ++i) CHECK(!s.inViewBy[i].known);

    // A system with nothing in view still reports 0.
    feed(rx, sentence("GAGSV,1,1,00,7"), t + 2 * kS);
    cycle(t + 3 * kS);
    rx.snapshot(t + 3 * kS, s);
    CHECK(s.inView.known && s.inView.value == 0 && s.inViewBy[hw::kGalileo].known);
    CHECK(!s.inViewBy[hw::kGps].known);
}

static std::vector<uint8_t> bytes(const char* hex) {
    std::vector<uint8_t> v;
    unsigned b;
    int n;
    while (sscanf(hex, " %2x%n", &b, &n) == 1) {
        v.push_back((uint8_t)b);
        hex += n;
    }
    return v;
}

static void ubxFrames() {
    // Published frames (SAM-M10Q integration manual UBX-22020019, 2.1.4):
    // a UBX-CFG-VALGET poll and two UBX-ACK-ACKs.
    std::vector<uint8_t> valget = bytes("B5 62 06 8B 14 00 00 04 00 00 01 00 A4 40 03 00 A4 40 05 00 A4 40 0A 00 A4 40 4C 15");
    uint8_t out[128];
    CHECK(ubx::frame(0x06, 0x8b, valget.data() + 6, 0x14, out, sizeof out) == valget.size());
    CHECK(!memcmp(out, valget.data(), valget.size()));
    CHECK(ubx::frame(0x06, 0x8b, valget.data() + 6, 0x14, out, valget.size() - 1) == 0);   // no room
    std::vector<uint8_t> ack = bytes("B5 62 05 01 02 00 06 8B 99 C2");
    const uint8_t answered[] = {0x06, 0x8b};
    CHECK(ubx::frame(ubx::kClassAck, ubx::kIdAck, answered, 2, out, sizeof out) == 10 && !memcmp(out, ack.data(), 10));
    uint8_t a, b;
    std::vector<uint8_t> ack2 = bytes("B5 62 05 01 02 00 06 41 4F 78");
    ubx::checksum(ack2.data() + 2, 6, &a, &b);
    CHECK(a == 0x4f && b == 0x78);

    // VALSET: a four-byte value as the manual's VALGET reply encodes one
    // (key 0x40a40001, value 0x0b71b000).
    const ubx::Item u4 = {0x40a40001, 0x0b71b000};
    std::vector<uint8_t> payload = bytes("00 01 00 00 01 00 A4 40 00 B0 71 0B");
    uint8_t expected[64];
    size_t n = ubx::frame(ubx::kClassCfg, ubx::kIdValset, payload.data(), payload.size(), expected, sizeof expected);
    CHECK(ubx::valset(&u4, 1, out, sizeof out) == n && !memcmp(out, expected, n));
    // One byte for L and U1, two for U2; eight-byte values are refused.
    const ubx::Item mixed[] = {{0x10310025, 1}, {0x209100ca, 0}, {0x30f6000a, 0x1234}};
    payload = bytes("00 01 00 00 25 00 31 10 01 CA 00 91 20 00 0A 00 F6 30 34 12");
    n = ubx::frame(ubx::kClassCfg, ubx::kIdValset, payload.data(), payload.size(), expected, sizeof expected);
    CHECK(ubx::valset(mixed, 3, out, sizeof out) == n && !memcmp(out, expected, n));
    const ubx::Item u8 = {0x50c70004, 0};
    CHECK(ubx::valset(&u8, 1, out, sizeof out) == 0);
    CHECK(ubx::valset(mixed, 3, out, n - 1) == 0);

    // Acknowledgements between NMEA sentences.
    nmea::Receiver rx;
    std::vector<uint8_t> stream = ack;
    std::string rmc = sentence("GNRMC,,V,,,,,,,,,,N") + "\r\n";
    stream.insert(stream.end(), rmc.begin(), rmc.end());
    uint8_t nak[10];
    const uint8_t refused[] = {0x06, 0x8a};
    ubx::frame(ubx::kClassAck, ubx::kIdNak, refused, 2, nak, sizeof nak);
    stream.insert(stream.end(), nak, nak + 10);
    rx.feed(stream.data(), 10, 0);
    CHECK(rx.acks().count == 1 && rx.acks().cls == 0x06 && rx.acks().id == 0x8b && rx.acks().ack);
    rx.feed(stream.data() + 10, stream.size() - 10, 0);
    CHECK(rx.acks().count == 2 && rx.acks().id == 0x8a && !rx.acks().ack);
    hw::Gps s;
    rx.snapshot(0, s);
    CHECK(rx.sentences() == 1 && s.badSentences == 0);

    // A broken frame is a bad sentence; a sync byte followed by a sentence
    // loses nothing.
    nak[8] ^= 1;
    rx.feed(nak, 10, 0);
    std::string noise = std::string("\xb5") + rmc;
    rx.feed((const uint8_t*)noise.data(), noise.size(), 0);
    rx.snapshot(0, s);
    CHECK(rx.acks().count == 2 && s.badSentences == 2 && rx.sentences() == 2);
    // An over-long frame is refused at its length.
    std::vector<uint8_t> big = bytes("B5 62 01 07 5C 00");
    rx.feed(big.data(), big.size(), 0);
    rx.feed((const uint8_t*)rmc.data(), rmc.size(), 0);
    rx.snapshot(0, s);
    CHECK(s.badSentences == 3 && rx.sentences() == 3);
}

// The start-up setup against a simulated receiver.
struct FakeGps {
    uint32_t baud = ubx::kFactoryBaud;   // the receiver's
    bool hears = true;                   // its RXD is connected
    bool answers = true, refuses = false;
    bool present = true;
    bool asleep = false;                 // in software standby
    bool keepsSettings = true;           // through standby
    uint32_t uart = 0;                   // the timer's
    uint32_t sentences = 0;
    ubx::Acks acks;
    ubx::Setup setup;
    std::vector<std::vector<uint8_t>> sent;
    int64_t now = 0;

    // One 100 ms poll: NMEA arrives when the rates match.
    void poll() {
        now += 100000;
        if (present && !asleep && uart == baud && now % kS == 0) ++sentences;
        uint8_t out[ubx::Setup::kMaxFrame];
        ubx::Setup::Step st = setup.step(now, sentences, acks, out, sizeof out);
        if (st.baud) uart = st.baud;
        if (!st.len) return;
        sent.emplace_back(out, out + st.len);
        if (!present || !hears) return;
        if (asleep) {   // any byte on its RXD wakes it
            asleep = false;
            if (!keepsSettings) baud = ubx::kFactoryBaud;
            return;
        }
        if (uart != baud) return;
        if (out[2] == ubx::kClassRxm && out[3] == ubx::kIdPmreq) {
            CHECK(st.len == 24 && out[4] == 16 && out[14] == 0x06 && out[18] == 0x08);
            asleep = true;
            return;
        }
        CHECK(out[2] == ubx::kClassCfg && out[3] == ubx::kIdValset);
        if (st.len == 20 && out[10] == 0x01 && out[13] == 0x40) {   // CFG-UART1-BAUDRATE
            baud = (uint32_t)out[14] | out[15] << 8 | out[16] << 16 | (uint32_t)out[17] << 24;
            return;
        }
        if (!answers) return;
        ++acks.count;
        acks.cls = ubx::kClassCfg;
        acks.id = ubx::kIdValset;
        acks.ack = !refuses;
    }
    void run(double seconds) {
        for (int i = 0; i < (int)(seconds * 10); ++i) poll();
    }
};

static void setupSequence() {
    // From the factory rate: probe 38400, fall back to 9600, move it, set up.
    FakeGps g;
    g.run(1);
    CHECK(g.uart == ubx::kBaud && g.setup.result() == hw::GpsSetup::Pending);
    g.run(5);
    CHECK(g.setup.result() == hw::GpsSetup::Ok && g.baud == ubx::kBaud && g.uart == ubx::kBaud);
    CHECK(g.sent.size() == 3 && g.sent[0].size() == 20);
    CHECK(g.sent[1].size() == 8 + 4 + 6 * 5 && g.sent[2].size() == 8 + 4 + 13 * 5);
    // Every frame sent carries a good checksum.
    for (const auto& f : g.sent) {
        uint8_t a, b;
        ubx::checksum(f.data() + 2, f.size() - 4, &a, &b);
        CHECK(f[0] == ubx::kSync1 && f[1] == ubx::kSync2 && a == f[f.size() - 2] && b == f[f.size() - 1]);
    }
    // The signals: BeiDou B1I off (it excludes GLONASS), GLONASS on.
    const std::vector<uint8_t>& sig = g.sent[2];
    auto value = [&](uint32_t key) {
        for (size_t i = 10; i + 5 <= sig.size() - 2; i += 5)
            if (((uint32_t)sig[i] | sig[i + 1] << 8 | sig[i + 2] << 16 | (uint32_t)sig[i + 3] << 24) == key) return (int)sig[i + 4];
        return -1;
    };
    CHECK(value(0x1031000d) == 0 && value(0x1031000f) == 1 && value(0x10310025) == 1 && value(0x10310018) == 1);
    CHECK(value(0x1031001f) == 1 && value(0x10310021) == 1 && value(0x10310022) == 1 && value(0x10310024) == 1);
    g.run(30);   // then it only listens
    CHECK(g.sent.size() == 3 && g.setup.result() == hw::GpsSetup::Ok);

    // Already at 38400 (the timer restarted, the receiver kept power).
    FakeGps warm;
    warm.baud = ubx::kBaud;
    warm.run(2);
    CHECK(warm.setup.result() == hw::GpsSetup::Ok && warm.sent.size() == 2 && warm.uart == ubx::kBaud);

    // Refused.
    FakeGps refused;
    refused.refuses = true;
    refused.run(8);
    CHECK(refused.setup.result() == hw::GpsSetup::Rejected && refused.uart == ubx::kBaud);

    // No acknowledgement: three tries of the first message.
    FakeGps silent;
    silent.answers = false;
    silent.run(12);
    CHECK(silent.setup.result() == hw::GpsSetup::NoAnswer && silent.sent.size() == 1 + ubx::Setup::kTries);

    // Its RXD not connected: stays at 9600 and keeps reading it.
    FakeGps deaf;
    deaf.hears = false;
    deaf.run(20);
    CHECK(deaf.setup.result() == hw::GpsSetup::NoAnswer && deaf.uart == ubx::kFactoryBaud);
    CHECK(deaf.sent.size() == (size_t)ubx::Setup::kBaudTries);
    uint32_t heard = deaf.sentences;
    deaf.run(10);
    CHECK(deaf.sentences > heard && deaf.sent.size() == (size_t)ubx::Setup::kBaudTries);

    // Nothing at either rate: tries waking a possibly-sleeping receiver, then reports no data.
    FakeGps none;
    none.present = false;
    none.run(10);
    CHECK(none.setup.result() == hw::GpsSetup::NoData && !none.sent.empty() &&
          none.sent[0].size() == ubx::Setup::kWakeBytes && none.sent[0][0] == 0xff);
    none.present = true;
    none.run(10);
    CHECK(none.setup.result() == hw::GpsSetup::Ok && none.uart == ubx::kBaud);

    // Power cycled after the setup: back at 9600, so it is found and set up again.
    none.baud = ubx::kFactoryBaud;
    none.run(5.5);
    CHECK(none.setup.result() == hw::GpsSetup::Pending);
    none.run(10);
    CHECK(none.setup.result() == hw::GpsSetup::Ok && none.baud == ubx::kBaud);
}

// Software standby while the timer rests, and back.
static void standby() {
    FakeGps g;
    g.baud = ubx::kBaud;
    g.run(3);
    CHECK(g.setup.result() == hw::GpsSetup::Ok);
    size_t sent = g.sent.size();
    g.setup.sleep();
    g.run(0.1);
    CHECK(g.asleep && g.setup.result() == hw::GpsSetup::Asleep && g.sent.size() == sent + 1);
    g.run(60);   // silent, but not set up again
    CHECK(g.asleep && g.setup.result() == hw::GpsSetup::Asleep && g.sent.size() == sent + 1);
    g.setup.wake();
    g.run(0.1);
    CHECK(!g.asleep && g.sent.back().size() == ubx::Setup::kWakeBytes && g.sent.back()[0] == 0xff);
    CHECK(g.setup.result() == hw::GpsSetup::Pending);
    g.run(4);
    CHECK(g.setup.result() == hw::GpsSetup::Ok && g.uart == ubx::kBaud);

    // It lost its settings in standby: found at 9600 and set up again.
    g.keepsSettings = false;
    g.setup.sleep();
    g.run(5);
    CHECK(g.asleep);
    g.setup.wake();
    g.run(8);
    CHECK(g.setup.result() == hw::GpsSetup::Ok && g.baud == ubx::kBaud && g.uart == ubx::kBaud);

    // Timer restarted (e.g. OTA reboot) while battery kept the receiver in
    // software standby: setup wakes it instead of looping in NoData forever.
    FakeGps rebooted;
    rebooted.asleep = true;
    rebooted.keepsSettings = false;
    rebooted.run(10);
    CHECK(!rebooted.asleep && rebooted.setup.result() == hw::GpsSetup::Ok && rebooted.baud == ubx::kBaud &&
          rebooted.uart == ubx::kBaud);

    // Not set up yet (no answer): sleep() waits; it is not put to sleep unheard.
    FakeGps deaf;
    deaf.hears = false;
    deaf.setup.sleep();
    deaf.run(20);
    CHECK(!deaf.asleep && deaf.setup.result() == hw::GpsSetup::NoAnswer);
    // Woken before it slept: nothing sent.
    FakeGps quick;
    quick.baud = ubx::kBaud;
    quick.setup.sleep();
    quick.setup.wake();
    quick.run(3);
    CHECK(!quick.asleep && quick.setup.result() == hw::GpsSetup::Ok && quick.sent.size() == 2);
}

int main() {
    checksumsAndFields();
    receiverSnapshot();
    ppsClock();
    receiverWithPulses();
    inViewCycles();
    ubxFrames();
    setupSequence();
    standby();
    printf("test_gps: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
