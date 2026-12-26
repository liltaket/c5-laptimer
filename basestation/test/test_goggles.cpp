// Lap times for goggles (common/goggles.cpp): the packets, against a grid as
// the goggles keep it, and the laps, from the timer's own passes over the
// simulated link.
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "goggles.h"
#include "laprf_usb.h"
#include "link_air.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define SAME(a, b) do { ++checks; std::string x_ = (a), y_ = (b); if (x_ != y_) { ++fails; printf("FAIL %s:%d: \"%s\", expected \"%s\"\n", __FILE__, __LINE__, x_.c_str(), y_.c_str()); } } while (0)

using namespace goggles;

// Goggles: what a packet does to the text layer and what is drawn of it.
struct Screen {
    std::string layer[kRows], drawn[kRows];
    int packets = 0, clocks = 0;
    std::string clock;
    bool good = true;
    Screen() { for (auto& r : layer) r.assign(kCols, ' '); for (auto& r : drawn) r.assign(kCols, ' '); }
    static uint8_t crc(const uint8_t* p, size_t n) {
        unsigned c = 0;
        for (size_t i = 0; i < n; ++i) {
            c ^= p[i];
            for (int b = 0; b < 8; ++b) c = c & 0x80 ? ((c << 1) ^ 0xD5) & 0xFF : c << 1;
        }
        return (uint8_t)c;
    }
    void take(const uint8_t* p, size_t n) {
        ++packets;
        while (n) {
            int function = n < 9 ? 0 : p[4] | p[5] << 8;
            if (n < 9 || p[0] != '$' || p[1] != 'X' || p[2] != '<' || p[3] || (function != 0x00B6 && function != 0x030E)) { good = false; return; }
            size_t len = p[6] | p[7] << 8;
            if (len > 64 || n < 9 + len || crc(p + 3, 5 + len) != p[8 + len]) { good = false; return; }
            const uint8_t* q = p + 8;
            if (function == 0x030E) {
                char t[40];
                snprintf(t, sizeof t, "%d-%02d-%02d %02d:%02d:%02d", q[0] + 1900, q[1] + 1, q[2], q[3], q[4], q[5]);
                clock = t, ++clocks, good &= len == 6;
            } else if (q[0] == 2) for (auto& r : layer) r.assign(kCols, ' ');
            else if (q[0] == 3 && len > 4 && q[1] < kRows && q[2] + len - 4 <= kCols && !q[3]) layer[q[1]].replace(q[2], len - 4, (const char*)q + 4, len - 4);
            else if (q[0] == 4) for (unsigned i = 0; i < kRows; ++i) drawn[i] = layer[i];
            else good = false;
            p += 9 + len;
            n -= 9 + len;
        }
    }
    std::string text() const {   // what is drawn, "row:text", with more rows after each other
        std::string s;
        for (unsigned i = 0; i < kRows; ++i) {
            size_t a = drawn[i].find_first_not_of(' '), b = drawn[i].find_last_not_of(' ');
            if (a != std::string::npos) s += std::to_string(i) + ":" + drawn[i].substr(a, b - a + 1);
        }
        return s;
    }
};

static std::string hashed;
static uint8_t digest[16];
static void md5(const uint8_t* d, size_t n, uint8_t* out) { hashed.assign((const char*)d, n); memcpy(out, digest, 16); }

// The base station with it: the link, the laps and the packets, one a poll.
struct Base {
    Timer t;
    Air a;
    Goggles g;
    std::map<std::string, Screen> screens;   // by UID
    uint32_t round = 0;
    bool saved = false;
    std::set<uint8_t> off;   // the last byte of the UIDs nobody answers
    explicit Base(uint16_t boot = 7) : t(boot), a(&t) {}
    void run(uint32_t ms) {
        for (uint32_t end = a.now + ms; a.now < end;) {
            bool on = a.poll.on;
            a.run(1);
            g.follow(a.link, a.now);
            if (on || !a.poll.on) continue;
            ++round;
            Uid to;
            uint8_t p[kMaxFrame];
            size_t n;
            while (g.next(a.now, round, &to, p, &n)) screens[std::string((char*)to.b, 6)].take(p, n), g.told(!off.count(to.b[5]));
        }
    }
    std::string api(const char* method, const char* form, int want = 200) {
        char out[2048];
        size_t len;
        int s = g.api(method, form, a.link, a.now, md5, Radio{}, &saved, out, sizeof out, &len);
        ++checks;
        if (s != want) ++fails, printf("FAIL %s: %d, %s\n", form, s, out);
        return std::string(out, len);
    }
    uint32_t timerNow() const { return a.now + 50000; }
    // A pass now, and what the pilot at the UID 2,0,0,0,0,<k> then sees.
    void pass(unsigned seat, bool doubt = false) {
        t.station.addPass((uint8_t)seat, timerNow(), (uint16_t)(900 | (doubt ? laprf::kDoubt : 0)));
        t.session.pass(seat, timerNow());
    }
    std::string seen(uint8_t k) {
        const char u[6] = {2, 0, 0, 0, 0, (char)k};
        const Screen& s = screens[std::string(u, 6)];
        CHECK(s.good);
        return s.text();
    }
};

static void testUid() {
    Uid u;
    CHECK(parseUid("13,2,255,0,5,6", &u) && u.b[0] == 12 && u.b[2] == 255 && u.b[5] == 6);
    for (const char* bad : {"", "1,2,3,4,5", "1,2,3,4,5,6,7", "1,2,3,4,5,256", "1,2,3,4,5,", "1,,3,4,5,6", "1,2,3,4,5,6 ", "a,2,3,4,5,6",
                            "0,0,0,0,0,0", "1,0,0,0,0,0", "-1,2,3,4,5,6", "1,2,3,4,5,0006", "1,2,3,4,5,99999999999999"})
        CHECK(!parseUid(bad, &u));
    CHECK(u.b[0] == 12);
    // The digest is md5sum's of the text hashed.
    const uint8_t d1[16] = {0x3B, 0x93, 0x3B, 0x37, 0xB1, 0xE4, 0x73, 0xC8, 0x50, 0x34, 0x34, 0xDA, 0x8F, 0xC8, 0xF6, 0x6B};
    memcpy(digest, d1, 16);
    CHECK(phraseUid("6d7920706872617365", md5, &u));
    SAME(hashed, "-DMY_BINDING_PHRASE=\"my phrase\"");
    CHECK(u.b[0] == (d1[0] & 0xFE) && !memcmp(u.b + 1, d1 + 1, 5));
    CHECK(phraseUid("486AC3a46C746526636f3D31", md5, &u));   // what a form could not hold as it is
    SAME(hashed, "-DMY_BINDING_PHRASE=\"Hj\xC3\xA4lte&co=1\"");
    std::string longest(2 * kMaxPhrase, '6');
    CHECK(phraseUid(longest.c_str(), md5, &u) && hashed.size() == 21 + kMaxPhrase + 1);
    CHECK(!phraseUid((longest + "66").c_str(), md5, &u) && !phraseUid("", md5, &u) && !phraseUid("6", md5, &u) && !phraseUid("6g", md5, &u));
}

static void testFrame() {
    uint8_t p[kMaxFrame];
    Screen s;
    size_t n = frame(4, "12.34 +0.35", p, sizeof p);
    s.take(p, n);
    SAME(s.text(), "4:12.34 +0.35");
    CHECK(s.good && s.drawn[4].find('1') == (kCols - 11) / 2);
    n = frame(17, std::string(kTextLen, 'W').c_str(), p, sizeof p);
    CHECK(n == kMaxFrame && n <= 250);   // an ESP-NOW packet's most
    s.take(p, n);
    SAME(s.text(), "17:" + std::string(kTextLen, 'W'));
    s.take(p, frame(17, "", p, sizeof p));
    SAME(s.text(), "");
    CHECK(s.good && s.packets == 3);
    CHECK(!frame(18, "1", p, sizeof p) && !frame(4, std::string(kTextLen + 1, 'W').c_str(), p, sizeof p) && !frame(4, "12.34", p, 30));
    // The bytes themselves: clear and draw.
    n = frame(0, "", p, sizeof p);
    const uint8_t want[] = {'$', 'X', '<', 0, 0xB6, 0, 1, 0, 2, Screen::crc((const uint8_t*)"\x00\xB6\x00\x01\x00\x02", 6),
                            '$', 'X', '<', 0, 0xB6, 0, 1, 0, 4, Screen::crc((const uint8_t*)"\x00\xB6\x00\x01\x00\x04", 6)};
    CHECK(n == sizeof want && !memcmp(p, want, n));
}

static void testText() {
    char out[kTextLen + 1];
    auto line = [&](unsigned show, const Line& l) { memset(out, 'x', sizeof out); lineText((uint8_t)show, l, out); return std::string(out); };
    auto text = [&](uint32_t lap, uint32_t best) { return line(kShowAtFirst, {1, lap, best, 0, 0}); };
    SAME(text(12340, 0), "12.34");
    SAME(text(12340, 11990), "12.34 +0.35");
    SAME(text(11990, 12340), "11.99 -0.35");
    SAME(text(12340, 12340), "12.34 +0.00");
    SAME(text(75004, 74996), "75.00 +0.00");   // the numbers shown add up
    // Each choice alone, all three at a time, and none.
    SAME(line(0, kExample), "");
    SAME(line(1, kExample), "LAP 7");
    SAME(line(2, kExample), "12.34");
    SAME(line(4, kExample), "+0.35");
    SAME(line(8, kExample), "BEST 11.99");
    SAME(line(16, kExample), "3 IN ROW 36.90");
    SAME(line(6, kExample), "12.34 +0.35");
    SAME(line(7, kExample), "LAP 7  12.34  +0.35");
    SAME(line(14, kExample), "12.34  +0.35  BEST 11.99");
    SAME(line(28, kExample), "+0.35  BEST 11.99  3 IN ROW 36.90");
    SAME(line(3, kExample), "LAP 7  12.34");
    // What there is none of is left out, with its spaces.
    const Line first = {1, 12340, 0, 12340, 0};
    SAME(line(7, first), "LAP 1  12.34");
    SAME(line(14, first), "12.34  BEST 12.34");
    SAME(line(25, first), "LAP 1  BEST 12.34");
    SAME(line(4, first) + line(20, first), "");
    SAME(line(14, {3, 12340, 12540, 12340, 0}), "12.34  -0.20  BEST 12.34");
    // The longest there is, and one that cannot be: nothing, never a number cut short.
    unsigned most = 0;
    for (unsigned show = 0; show < 32; ++show)
        if (validShow(show)) most = std::max(most, (unsigned)line(show, {65535, 3600000, 1, 3600000, 10800000}).size());
    SAME(line(25, {65535, 3600000, 1, 3600000, 10800000}), "LAP 65535  BEST 3600.00  3 IN ROW 10800.00");
    CHECK(most == kTextLen && kTextLen <= kCols && kTextLen + 4 <= kMaxPayload);
    SAME(line(28, {65535, 1, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF}), "");
    CHECK(validShow(0) && validShow(28) && !validShow(15) && !validShow(31) && !validShow(32) && !validShow(-1) && !validShow(1L << 20));
    // As JavaScript's toFixed(2): on each side of a half, and on one.
    CHECK(hundredths(1005) == 100 && hundredths(1015) == 101 && hundredths(1025) == 102 && hundredths(1125) == 113 && hundredths(1625) == 163);
    CHECK(hundredths(9) == 1 && hundredths(4) == 0);
}

static void testPractice() {
    Base b;
    b.run(500);
    b.api("POST", "pilot=anna&uid=2,0,0,0,0,1");
    CHECK(b.saved);
    b.api("POST", "pilot=bo&uid=3,0,0,0,0,2");
    b.api("POST", "seats=anna,,bo,,,,,");
    b.api("POST", "min_lap=4000&max_lap=60000");
    b.run(1000);
    b.pass(0);
    b.run(2000);
    SAME(b.seen(1), "");            // no lap yet
    b.run(8000);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:10.00");
    SAME(b.seen(2), "");
    b.run(2400);
    b.pass(0);                      // sooner than the minimum lap: not one, and the clock goes on
    b.run(kShowMs);
    SAME(b.seen(1), "");            // cleared after a while
    b.run(9500 - 3000 - kShowMs);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:9.50 -0.50");
    b.run(9400);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:10.00 +0.50");
    b.run(1000);
    int packets = b.screens[std::string("\2\0\0\0\0\1", 6)].packets;
    b.run(20000);
    CHECK(b.screens[std::string("\2\0\0\0\0\1", 6)].packets == packets + (int)kSends);   // the clear, and then no more
    b.run(60000 - 21600 + 1000);
    b.pass(0);                      // longer than the maximum lap: a new run
    b.run(600);
    SAME(b.seen(1), "");
    b.run(9400);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:10.00 +0.50");   // the best is still there
    b.run(3000);
    b.a.loseDown = true;            // a pass from before the new session that comes after it
    b.pass(0);
    b.run(1000);
    b.api("POST", "fresh=1");
    CHECK(!b.saved);
    b.a.loseDown = false;
    b.run(8400);
    b.pass(0);                      // the first of the session: no lap
    b.run(600);
    SAME(b.seen(1), "");
    b.run(9400);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:10.00");
    // A new session for others only, then for her.
    b.api("POST", "fresh=bo,stranger");
    b.run(9400);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:10.00 +0.00");
    b.api("POST", "fresh=bo,anna");
    b.run(9400);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "");
    b.run(9400);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:10.00");
    // On another row at once.
    b.api("POST", "row=15");
    b.run(9400);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "15:10.00 +0.00");
}

// Nobody is shown another pilot's lap.
static void testSeats() {
    Base b;
    b.run(500);
    for (const char* f : {"pilot=anna&uid=2,0,0,0,0,1", "pilot=bo&uid=2,0,0,0,0,2", "seats=anna,,,,,,,"}) b.api("POST", f);
    b.pass(0);
    b.run(5000);
    b.api("POST", "seats=bo,,,,,,,");
    b.run(5000);
    b.pass(0);              // Bo's first: not a lap since Anna's
    b.run(1000);
    SAME(b.seen(1), "");
    SAME(b.seen(2), "");
    b.run(7000);
    b.pass(0);
    b.run(1000);
    SAME(b.seen(1), "");
    SAME(b.seen(2), "4:8.00");
    b.api("POST", "seats=bo,,,,,,,");   // the same again changes nothing
    CHECK(!b.saved);
    b.run(6000);
    b.pass(0);
    b.run(600);
    SAME(b.seen(2), "4:7.00 -1.00");
    // Another phone's pilots, which this one leaves where they are.
    b.api("POST", "seats=*,*,*,*,*,*,*,anna");
    CHECK(b.api("GET", "").find("\"seats\":[\"bo\",null,null,null,null,null,null,\"anna\"]") != std::string::npos);
    b.run(6000);
    b.pass(0);
    b.run(600);
    SAME(b.seen(2), "4:6.60 -0.40");
    b.api("POST", "seats=*,*,*,*,*,*,*,");
    // A pilot the base station knows nothing of, and nobody.
    b.run(6000);
    b.api("POST", "seats=stranger,,,,,,,");
    CHECK(b.api("GET", "").find("\"seats\":[null,null") != std::string::npos);
    b.pass(0), b.run(7000), b.pass(0), b.run(1000);
    SAME(b.seen(1) + b.seen(2), "");
    // Anna's best goes with her to another seat.
    b.api("POST", "seats=,anna,,,,,,");
    b.pass(1), b.run(7000), b.pass(1), b.run(600);
    SAME(b.seen(1), "4:7.00");
    b.api("POST", "seats=,,,anna,,,,");
    b.pass(3), b.run(8000), b.pass(3), b.run(600);
    SAME(b.seen(1), "4:8.00 +1.00");
    // Passes from before the page named her that come after it.
    b.run(5000);
    b.a.loseDown = true;
    b.pass(5), b.run(1000);
    b.api("POST", "seats=,,,,,anna,,");
    b.a.loseDown = false;
    b.run(4000);
    b.pass(5), b.run(1000);
    SAME(b.seen(1), "");
}

static void testRound() {
    Base b;
    b.run(500);
    for (const char* f : {"pilot=anna&uid=2,0,0,0,0,1", "pilot=bo&uid=2,0,0,0,0,2", "seats=anna,bo,,,,,,"}) b.api("POST", f);
    racelogic::Format f;
    f.laps = 2, f.holeshot = true, f.minLapDs = 60;
    CHECK(b.t.session.setFormat(f));
    b.pass(0);
    b.run(3000);
    CHECK(b.t.session.start(b.timerNow(), 2000));
    b.run(5000);
    b.pass(0);                 // the holeshot: outside a round it would be a lap of 8 s
    b.run(1000);
    SAME(b.seen(1), "");
    b.run(4500);
    b.pass(0);                 // 5.5 s: under the round's minimum lap, over the page's
    b.run(1000);
    SAME(b.seen(1), "");
    b.run(500);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:7.00");
    b.pass(1);
    b.run(6000);
    b.pass(0);                 // their second and last
    b.run(600);
    SAME(b.seen(1), "4:6.60 -0.40");
    b.run(6000);
    SAME(b.seen(1), "");
    b.pass(0);                 // finished: this is nothing in the round
    b.run(600);
    SAME(b.seen(1), "");
    b.pass(1), b.run(7000), b.pass(1), b.run(1000);
    CHECK(b.t.session.state() == racelogic::State::Idle);
    SAME(b.seen(2), "4:7.00 -6.20");
    // The next round's best starts again; without a holeshot the first lap runs from the start.
    b.run(20000);
    f.holeshot = false;
    CHECK(b.t.session.setFormat(f) && b.t.session.start(b.timerNow(), 1000));
    b.run(10000);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:9.00");
    // Over time: the pass after it is the last.
    b.t.session.stop(b.timerNow());
    b.run(6000);
    f.endBy = racelogic::EndBy::Time, f.mins = 1;
    CHECK(b.t.session.setFormat(f) && b.t.session.start(b.timerNow(), 0));
    b.pass(1), b.run(10000), b.pass(1), b.run(40000), b.pass(0), b.run(11000);
    b.pass(0), b.run(600);
    SAME(b.seen(1), "4:11.00 -39.00");
    b.run(7000), b.pass(0), b.run(600);
    SAME(b.seen(1), "");
}

// Late passes, restarts at either end, and an older timer.
static void testLateAndRestarts() {
    Base b;
    b.run(500);
    b.api("POST", "pilot=anna&uid=2,0,0,0,0,1");
    b.api("POST", "seats=anna,,,,,,,");
    b.pass(0), b.run(7000);
    b.a.loseDown = true;
    b.pass(0), b.run(kLateMs + 1000);
    b.a.loseDown = false;
    b.run(3000);
    SAME(b.seen(1), "");                       // too old to show
    CHECK(b.screens.empty() || b.screens.begin()->second.packets == 0);
    b.pass(0), b.run(600);
    SAME(b.seen(1), "4:9.00 +2.00");           // but it counted
    // The base station restarts: it gets the passes again and shows none of them, but knows the best.
    Settings kept = b.g.settings();
    b.run(kLateMs);
    b.a.link = base::Link();
    b.a.link.setModulation(kFast);
    b.a.link.setRun(99);
    b.g = Goggles();
    b.screens.clear();
    CHECK(b.g.restore(&kept, sizeof kept));
    b.run(3000);
    CHECK(b.screens.empty());
    b.pass(0), b.run(600);
    SAME(b.seen(1), "4:8.60 +1.60");
    // The timer restarts: another clock, no lap over it.
    Timer t2(8);
    b.t = t2;
    b.a.run(1);
    b.run(8000);
    b.pass(0), b.run(1000);
    SAME(b.seen(1), "");
    b.run(6000), b.pass(0), b.run(600);
    SAME(b.seen(1), "4:7.00");
    // An older timer has no rounds: practice.
    Base o;
    o.t.older = true;
    o.run(500);
    o.api("POST", "pilot=anna&uid=2,0,0,0,0,1");
    o.api("POST", "seats=anna,,,,,,,");
    o.pass(0), o.run(7000), o.pass(0), o.run(600);
    SAME(o.seen(1), "4:7.00");
}

// Seats named while no timer is heard count from then.
// It starts again in a round, and first gets the newest passes, which are the
// others': the pilot's next one ends no lap from the round's start.
static void testNewestFirst() {
    for (bool holeshot : {false, true}) {
        Base b;
        b.a.link.setModulation(air::kModulation);
        b.run(3000);
        b.api("POST", "pilot=anna&uid=2,0,0,0,0,1");
        b.api("POST", "seats=anna,,,,,,,");
        racelogic::Format f;
        f.laps = 20, f.holeshot = holeshot, f.minLapDs = 50;
        CHECK(b.t.session.setFormat(f));
        b.run(3000);
        b.t.session.start(b.timerNow(), 0);
        b.run(3000);
        auto lap = [&] { for (unsigned s = 0; s < 8; ++s) b.pass(s), b.run(1500); };
        for (int i = 0; i < 6; ++i) lap();
        const Settings kept = b.g.settings();
        b.a.link = base::Link();
        b.a.link.setModulation(air::kModulation);
        b.a.link.setRun(99);
        b.g = Goggles();
        b.screens.clear();
        b.g.restore(&kept, sizeof kept);
        while (!b.a.link.olderComing()) b.run(1);
        b.pass(0);
        while (b.a.link.olderComing()) {
            b.run(1);
            CHECK(b.seen(1).empty());
        }
        b.run(12000 - 1500);
        b.pass(0);
        b.run(1500);
        CHECK(b.seen(1).find("4:1") == 0);   // 10 to 19 s
    }
}

static void testNamedBeforeTimer() {
    Base b;
    b.a.loseDown = true;
    b.t.state.nowMs = 40000;
    b.run(3000);
    b.pass(0);
    b.run(100);
    b.api("POST", "pilot=anna&uid=2,0,0,0,0,1");
    b.api("POST", "seats=anna,,,,,,,");
    CHECK(!b.g.settings().seats[0].placed);
    b.run(100);
    b.a.loseDown = false;
    b.run(5000);
    CHECK(b.g.settings().seats[0].placed);
    b.pass(0), b.run(1000);
    SAME(b.seen(1), "");                        // the pass before was another's
    b.run(5000), b.pass(0), b.run(600);
    SAME(b.seen(1), "4:6.00");
}

// Lost packets on the link do not lose or repeat a text; two pilots at once
// each get theirs, in polls of their own.
static void testLossAndTwo() {
    Base b;
    b.run(500);
    for (const char* f : {"pilot=anna&uid=2,0,0,0,0,1", "pilot=bo&uid=2,0,0,0,0,2", "seats=anna,bo,,,,,,"}) b.api("POST", f);
    b.a.loss = 20;
    b.pass(0), b.pass(1), b.run(6000);
    b.pass(0), b.run(1000), b.pass(1), b.run(1500);
    SAME(b.seen(1), "4:6.00");
    SAME(b.seen(2), "4:7.00");
    b.run(10000);
    SAME(b.seen(1) + b.seen(2), "");
    for (auto& s : b.screens) CHECK(s.second.packets == 2 * (int)kSends);
    // At most one packet for each pilot in a poll.
    b.api("POST", "pilot=anna&test=1");
    Uid to;
    uint8_t p[kMaxFrame];
    size_t n;
    CHECK(b.g.next(b.a.now, 5000, &to, p, &n) && !b.g.next(b.a.now, 5000, &to, p, &n));
    CHECK(b.g.next(b.a.now, 5001, &to, p, &n) && !b.g.next(b.a.now, 5002, &to, p, &n));
}

// Goggles that do not answer: said after two texts, until something is
// answered.
static void testSilent() {
    Base b;
    b.run(500);
    for (const char* f : {"pilot=anna&uid=2,0,0,0,0,1", "pilot=bo&uid=2,0,0,0,0,2", "seats=anna,bo,,,,,,"}) b.api("POST", f);
    auto silent = [&] { std::string j = b.api("GET", ""); size_t a = j.find("\"silent\":") + 9; return j.substr(a, j.find(']', a) + 1 - a); };
    SAME(silent(), "[]");
    // The clock goes to goggles that are off too: that says nothing.
    char f[160], out[256];
    size_t len;
    unsigned long run;
    long long now;
    CHECK(b.a.link.api("GET", "/api/time", "", b.a.now, out, sizeof out, &len) == 200 && sscanf(out, "{\"run\":%lu,\"now\":%lld", &run, &now) == 2);
    snprintf(f, sizeof f, "run=%lu&now=%lld&utc=1797940800000&rtt=20&tz=60", run, now);
    CHECK(b.a.link.api("POST", "/api/time", f, b.a.now, out, sizeof out, &len) == 200);
    b.off = {2};
    b.run(1500000);
    SAME(silent(), "[]");
    CHECK(b.screens[std::string("\2\0\0\0\0\2", 6)].clocks == 3);
    b.pass(0), b.pass(1), b.run(7000);
    b.pass(0), b.pass(1), b.run(1000);
    SAME(silent(), "[]");   // one lap
    b.run(11000);
    b.pass(0), b.pass(1), b.run(2000);
    SAME(silent(), "[\"bo\"]");
    b.run(20000);
    SAME(silent(), "[\"bo\"]");
    b.off = {};
    b.api("POST", "pilot=bo&test=1"), b.run(1000);
    SAME(silent(), "[]");
    // One packet of a text's two is enough.
    b.off = {2};
    b.api("POST", "pilot=bo&test=1"), b.run(8000);
    Uid to;
    uint8_t p[kMaxFrame];
    size_t n;
    for (uint32_t k = 0; k < 4; ++k) {
        if (!(k & 1)) b.api("POST", "pilot=bo&test=1");
        CHECK(b.g.next(b.a.now, 90000 + k, &to, p, &n));
        b.g.told(k & 1 ? false : true);
    }
    SAME(silent(), "[]");
    // Another address: nothing is known of it, also of the packet on its way.
    for (int k = 0; k < 2; ++k) b.api("POST", "pilot=bo&test=1"), b.run(1000);
    SAME(silent(), "[\"bo\"]");
    b.api("POST", "pilot=bo&test=1");
    CHECK(b.g.next(b.a.now, 91000, &to, p, &n));
    b.api("POST", "pilot=bo&uid=2,0,0,0,0,3");
    b.g.told(false);
    SAME(silent(), "[]");
}

// The goggles' clock.
// Every poll has time for a packet, also the shortest at the faster speed, and
// none begins after the poll.
static void testRoomInPoll() {
    for (const air::Modulation& m : {air::kModulation, air::kNear})
        for (size_t n = gate::kPollBytes + seal::kTagBytes; n <= sx::kMaxPayload; ++n) {
            const uint32_t ms = air::airtimeUs(m, n) / 1000, until = goggles::sendUntilMs(ms);
            CHECK(until > goggles::kIntoPollMs + 1 && until + goggles::kBeforeEndMs / 2 < ms);
        }
    CHECK(goggles::sendUntilMs(111) == 86);   // a poll without a command, at the usual speed
}

static void testClock() {
    auto at = [](int64_t ms) {
        Screen s;
        uint8_t p[kMaxFrame];
        size_t n = clockFrame(ms, p, sizeof p);
        CHECK(n == 15);
        s.take(p, n);
        CHECK(s.good && s.clocks == 1);
        return s.clock;
    };
    SAME(at(0), "1970-01-01 00:00:00");
    SAME(at(1797940800000LL), "2026-12-22 12:00:00");
    SAME(at(1798761599499LL), "2026-12-31 23:59:59");
    SAME(at(1798761599500LL), "2027-01-01 00:00:00");
    SAME(at(1835438400000LL), "2028-02-29 12:00:00");
    SAME(at(1835524800000LL), "2028-03-01 12:00:00");
    SAME(at(4102444799000LL), "2099-12-31 23:59:59");

    Base b;
    const std::string anna("\2\0\0\0\0\1", 6);
    b.run(3000);
    b.api("POST", "pilot=anna&uid=2,0,0,0,0,1");
    b.run(3000);
    CHECK(b.screens[anna].clocks == 0);   // the time is not known
    char f[160], out[256];
    size_t n;
    CHECK(b.a.link.api("GET", "/api/time", "", b.a.now, out, sizeof out, &n) == 200);
    unsigned long run;
    long long now;
    CHECK(sscanf(out, "{\"run\":%lu,\"now\":%lld,\"utc\":null", &run, &now) == 2);
    snprintf(f, sizeof f, "run=%lu&now=%lld&utc=1797940800000&rtt=20&tz=60", run, now);
    CHECK(b.a.link.api("POST", "/api/time", f, b.a.now, out, sizeof out, &n) == 200);
    b.run(3000);
    CHECK(b.screens[anna].clocks == 1 && b.screens[anna].good && b.screens[anna].clock.substr(0, 17) == "2026-12-22 13:00:");
    b.run(kClockEveryMs - 5000);
    CHECK(b.screens[anna].clocks == 1);
    b.run(8000);
    CHECK(b.screens[anna].clocks == 2 && b.screens[anna].clock.substr(0, 17) == "2026-12-22 13:10:");
    // A lap goes first.
    b.api("POST", "seats=anna,,,,,,,");
    b.pass(0);
    b.run(10000);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:10.00");
}

// A pilot's goggles given to another: the page never has the UID to do it with.
static void testMove() {
    Base b;
    b.api("POST", "pilot=anna&uid=2,0,0,0,0,1&seats=,anna,,,,,,");
    b.api("POST", "pilot=bo&uid=2,0,0,0,0,2");
    const std::string was = b.api("GET", "");
    for (const char* bad : {"pilot=cleo&to=dora", "pilot=anna&to=bo", "pilot=anna&to=anna", "pilot=anna&to=", "pilot=anna&to=a b", "to=dora",
                            "pilot=anna&to=0123456789012345678901234", "pilot=anna&to=dora&row=99"}) {
        b.api("POST", bad, 400);
        CHECK(!b.saved && b.api("GET", "") == was);
    }
    SAME(b.api("POST", "pilot=anna&to=dora"), "{\"ok\":true}");
    CHECK(b.saved);
    // Anna's seat is not Dora's: nobody is shown another pilot's laps.
    CHECK(b.api("GET", "").find("\"pilots\":[\"dora\",\"bo\"],\"seats\":[null,null,") != std::string::npos);
    CHECK(b.g.settings().pilots[(unsigned)b.g.settings().find("dora")].uid.b[5] == 1);
    // What is kept is good after a restart, and Anna can have others.
    Goggles g;
    CHECK(g.restore(&b.g.settings(), sizeof(Settings)) && g.settings().find("dora") == 0 && g.settings().find("anna") < 0);
    b.api("POST", "pilot=anna&uid=2,0,0,0,0,3");
    CHECK(b.api("GET", "").find("\"pilots\":[\"dora\",\"bo\",\"anna\"]") != std::string::npos);
}

static void testApi() {
    Base b;
    SAME(b.api("GET", ""), "{\"row\":4,\"min_lap\":4000,\"max_lap\":60000,\"pilots\":[],\"seats\":[null,null,null,null,null,null,null,null],"
                           "\"show\":[],\"lines\":[],\"silent\":[],\"radio\":{\"on\":false,\"sent\":0,\"answered\":0,\"error\":null}}");
    CHECK(!b.g.settings().any());
    for (const char* bad : {"", "row=18", "row=-1", "pilot=anna", "pilot=an na&uid=2,0,0,0,0,1", "pilot=&uid=2,0,0,0,0,1", "pilot=anna&uid=2,0,0",
                            "pilot=anna&phrase=zz", "pilot=anna&test=1", "min_lap=0&max_lap=5", "min_lap=9&max_lap=5", "min_lap=9", "seats=a,b",
                            "seats=,,,,,,,,", "seats=,,,,,,,a\"b", "pilot=0123456789012345678901234&uid=2,0,0,0,0,1", "nonsense=1", "pilot=anna&show=2", "pilot=anna&so_far=7,0,0,0,0,0,0,0,0", "fresh=", "fresh=a,,b", "fresh=a b", "seats=*,*", "seats=**,,,,,,,"}) {
        std::string s = b.api("POST", bad, 400);
        CHECK(s.find("\"ok\":false") != std::string::npos && !b.saved);
    }
    // All of a request or none of it.
    b.api("POST", "pilot=anna&uid=2,0,0,0,0,1&row=99", 400);
    CHECK(!b.g.settings().any());
    b.api("POST", "pilot=anna&uid=2,0,0,0,0,1&row=9&seats=,anna,,,,,,");
    CHECK(b.saved);
    // Neither a UID nor a phrase comes back.
    const uint8_t d[16] = {201, 202, 203, 204, 205, 206};
    memcpy(digest, d, 16);
    b.api("POST", "pilot=pilot-1766412345678-12&phrase=6869");
    std::string s = b.api("GET", "");
    CHECK(s.find("\"pilots\":[\"anna\",\"pilot-1766412345678-12\"],\"seats\":[null,\"anna\",") != std::string::npos);
    CHECK(s.find("6869") == std::string::npos && s.find("202") == std::string::npos && s.find("2,0,0") == std::string::npos);
    b.api("POST", "pilot=anna&forget=1");
    CHECK(b.saved && b.api("GET", "").find("\"seats\":[null,null") != std::string::npos);
    b.api("POST", "pilot=anna&forget=1");   // twice is no error
    CHECK(!b.saved);
    char f[80];
    for (unsigned i = 1; i < kPilots; ++i) snprintf(f, sizeof f, "pilot=p%u&uid=2,0,0,0,0,%u", i, i), b.api("POST", f);
    b.api("POST", "pilot=onemore&uid=2,0,0,0,0,99", 400);
    b.api("POST", "pilot=p3&uid=2,0,0,0,0,99");   // a new UID for one there is
    CHECK(b.g.settings().pilots[(unsigned)b.g.settings().find("p3")].uid.b[5] == 99);
    // The longest answer and the longest list of seats fit where they go.
    Base w;
    std::string all = "seats=";
    for (unsigned i = 0; i < kPilots; ++i) {
        std::string id = std::string(kIdLen - 2, 'w') + (char)('a' + i) + "x";
        snprintf(f, sizeof f, "pilot=%s&uid=2,0,0,0,0,%u", id.c_str(), i + 1);
        w.api("POST", f);
        if (i < gate::kSeats) all += (i ? "," : "") + id;
    }
    w.api("POST", all.c_str());
    s = w.api("GET", "");
    CHECK(s.size() > 700 && s.back() == '}' && s.find("\"error\":null") != std::string::npos);
    CHECK(strlen("POST /api/goggles ") + all.size() < 256);   // the base station's USB line
    // Kept settings that are not these are not taken.
    Settings k = w.g.settings();
    Goggles g;
    CHECK(g.restore(&k, sizeof k) && g.settings().any() && !g.restore(&k, sizeof k - 1));
    k.row = 18;
    CHECK(!g.restore(&k, sizeof k) && g.settings().row == 4);
    k = Settings{};
    k.seats[0].pilot = 3;
    CHECK(!g.restore(&k, sizeof k));
}

// What each pilot has chosen, and what is kept of it.
static void testShow() {
    Base b;
    b.run(500);
    for (const char* f : {"pilot=anna&uid=2,0,0,0,0,1", "pilot=bo&uid=2,0,0,0,0,2", "seats=anna,bo,,,,,,"}) b.api("POST", f);
    auto has = [&](const char* part) { std::string j = b.api("GET", ""); ++checks; if (j.find(part) == std::string::npos) ++fails, printf("FAIL no %s in %s\n", part, j.c_str()); };
    has("\"show\":[6,6],\"lines\":[[\"12.34 +0.35\",null],[\"12.34 +0.35\",null]],");
    for (const char* bad : {"-1", "15", "31", "32", "64", "x", "", "99999999999"}) {
        SAME(b.api("POST", (std::string("pilot=anna&show=") + bad).c_str(), 400), "{\"ok\":false,\"error\":\"show is at most three of 1, 2, 4, 8 and 16\"}");
        CHECK(!b.saved && b.g.shows().show[0] == 6);
    }
    b.api("POST", "pilot=cleo&show=2", 400);
    b.api("POST", "pilot=anna&show=25");
    CHECK(b.saved);
    b.api("POST", "pilot=anna&show=25");
    CHECK(!b.saved);
    has("\"show\":[25,6],\"lines\":[[\"LAP 7  BEST 11.99  3 IN ROW 36.90\",null],[\"12.34 +0.35\",null]],");
    // The test is the example, and does not stand in for a lap.
    b.api("POST", "pilot=anna&test=1"), b.run(1000);
    SAME(b.seen(1), "4:LAP 7  BEST 11.99  3 IN ROW 36.90");
    has("36.90\",null]");
    b.run(kShowMs);
    SAME(b.seen(1), "");
    // A lap: said once it is sent, with how long ago, also after it is cleared.
    b.pass(0), b.pass(1), b.run(7000);
    b.pass(0), b.pass(1), b.run(3500);
    has("\"lines\":[[\"LAP 1  BEST 7.00\",3],[\"7.00\",3]],");
    b.run(6000);
    b.api("POST", "pilot=anna&test=1"), b.run(1000);
    has("\"lines\":[[\"LAP 1  BEST 7.00\",10],[\"7.00\",10]],");
    // Not before it is sent.
    b.off = {};
    b.run(5000);
    b.pass(1);
    for (int i = 0; i < 1000; ++i) b.a.run(1), b.g.follow(b.a.link, b.a.now);
    has("\"7.00\",");
    // Another choice: an example again. With nothing chosen nothing is sent, and there is no test.
    b.api("POST", "pilot=anna&show=0");
    has("\"lines\":[[\"\",null],");
    SAME(b.api("POST", "pilot=anna&test=1", 400), "{\"ok\":false,\"error\":\"nothing is chosen for these goggles\"}");
    b.run(kShowMs + 2000);
    const std::string anna("\2\0\0\0\0\1", 6);
    int packets = b.screens[anna].packets;
    b.pass(0), b.run(7000), b.pass(0), b.run(7000);
    CHECK(b.screens[anna].packets == packets);
    CHECK(b.g.settings().find("anna") == 0);   // the UID stays
    // Only the gap, on a first lap: nothing sent and nothing cleared.
    b.api("POST", "pilot=anna&show=4");
    b.api("POST", "fresh=anna");
    b.pass(0), b.run(7000), b.pass(0), b.run(7000);
    CHECK(b.screens[anna].packets == packets);
    b.pass(0), b.run(600);
    SAME(b.seen(1), "4:+0.00");

    // Kept beside the settings, which are as they were before there was a choice.
    static_assert(sizeof(Settings) == 572 && Settings::kVersion == 1, "an older version reads this block, or the UIDs are lost");
    b.api("POST", "pilot=anna&show=25"), b.api("POST", "pilot=bo&show=0");
    const Settings kept = b.g.settings();
    const Shows shows = b.g.shows();
    auto after = [&](const Settings& s, const Shows& c, size_t n = sizeof(Shows)) {
        Goggles g;
        CHECK(g.restore(&s, sizeof s));
        g.restoreShows(&c, n);
        return std::to_string(g.shows().show[0]) + "," + std::to_string(g.shows().show[1]);
    };
    SAME(after(kept, shows), "25,0");
    SAME(after(kept, shows, sizeof(Shows) - 1), "6,6");
    Shows other = shows;
    other.version = 2;
    SAME(after(kept, other), "6,6");
    other = shows, ++other.whose[0];               // another pilot's
    SAME(after(kept, other), "6,0");
    other = shows, other.show[0] = 31, other.show[1] = 32;
    SAME(after(kept, other), "6,6");
    Settings swapped = kept;                       // as an older version can have left it
    std::swap(swapped.pilots[0], swapped.pilots[1]);
    SAME(after(swapped, shows), "6,6");
    // It goes with the goggles, stays with a new UID, and is gone with them.
    b.api("POST", "pilot=anna&uid=2,0,0,0,0,7");
    has("\"show\":[25,0]");
    b.api("POST", "pilot=anna&to=dora");
    has("\"pilots\":[\"dora\",\"bo\"]"), has("\"show\":[25,0]");
    SAME(after(b.g.settings(), b.g.shows()), "25,0");
    b.api("POST", "pilot=dora&forget=1"), b.api("POST", "pilot=eve&uid=2,0,0,0,0,1");
    has("\"pilots\":[\"eve\",\"bo\"]"), has("\"show\":[6,0]");
    b.api("POST", "pilot=anna&uid=2,0,0,0,0,7&row=99", 400);
    has("\"show\":[6,0]");
}

// Lap number, best and three in a row, as the page has them.
static void testCounting() {
    Base b;
    b.run(500);
    for (const char* f : {"pilot=anna&uid=2,0,0,0,0,1", "pilot=bo&uid=2,0,0,0,0,2", "pilot=anna&show=25", "pilot=bo&show=7", "seats=anna,bo,,,,,,"}) b.api("POST", f);
    auto lap = [&](uint32_t ms, bool doubt = false) {   // a pass that long after the last, and what is seen
        b.run(ms - 600);
        b.pass(0, doubt), b.pass(1, doubt);
        b.run(600);
        return b.seen(1) + "|" + b.seen(2);
    };
    b.pass(0), b.pass(1), b.run(600);
    SAME(lap(10000), "4:LAP 1  BEST 10.00|4:LAP 1  10.00");
    SAME(lap(9000), "4:LAP 2  BEST 9.00|4:LAP 2  9.00  -1.00");
    SAME(lap(11000), "4:LAP 3  BEST 9.00  3 IN ROW 30.00|4:LAP 3  11.00  +2.00");
    SAME(lap(9500), "4:LAP 4  BEST 9.00  3 IN ROW 29.50|4:LAP 4  9.50  +0.50");
    // A pass the timer doubts: the lap it ends and the one it begins have numbers, are no best and break the row.
    SAME(lap(7000, true), "4:LAP 5  BEST 9.00  3 IN ROW 29.50|4:LAP 5  7.00");
    SAME(lap(7000), "4:LAP 6  BEST 9.00  3 IN ROW 29.50|4:LAP 6  7.00");
    SAME(lap(8000), "4:LAP 7  BEST 8.00  3 IN ROW 29.50|4:LAP 7  8.00  -1.00");
    SAME(lap(8000), "4:LAP 8  BEST 8.00  3 IN ROW 29.50|4:LAP 8  8.00  +0.00");
    SAME(lap(8000), "4:LAP 9  BEST 8.00  3 IN ROW 24.00|4:LAP 9  8.00  +0.00");
    // Longer than the longest lap: the number goes on, the row does not.
    SAME(lap(61000), "|");
    SAME(lap(6000), "4:LAP 10  BEST 6.00  3 IN ROW 24.00|4:LAP 10  6.00  -2.00");
    SAME(lap(6000), "4:LAP 11  BEST 6.00  3 IN ROW 24.00|4:LAP 11  6.00  +0.00");
    // Practice is stopped and goes on, as the page says it: with nobody on the channels between.
    b.api("POST", "seats=,,,,,,,"), b.run(1000), b.api("POST", "seats=anna,bo,,,,,,");
    lap(6000);
    SAME(b.seen(1), "");
    SAME(lap(7000), "4:LAP 12  BEST 6.00  3 IN ROW 24.00|4:LAP 12  7.00  +1.00");
    // To another channel: the same.
    b.run(6000), b.api("POST", "seats=bo,anna,,,,,,"), b.run(1000);
    SAME(lap(6000), "|");
    SAME(lap(6500), "4:LAP 13  BEST 6.00  3 IN ROW 24.00|4:LAP 13  6.50  +0.50");
    // A new session: from nothing.
    b.api("POST", "fresh=1");
    SAME(lap(6000), "|");
    SAME(lap(6500), "4:LAP 1  BEST 6.50|4:LAP 1  6.50");
    // A round has its own five, and the ones outside go on beside it.
    racelogic::Format f;
    f.laps = 4, f.holeshot = false, f.minLapDs = 60;
    CHECK(b.t.session.setFormat(f) && b.t.session.start(b.timerNow(), 0));
    SAME(lap(8100), "4:LAP 1  BEST 7.50|4:LAP 1  7.50");   // from the start, 600 ms after the last pass
    b.run(6000), b.api("POST", "fresh=1");       // it goes on in a new session
    SAME(lap(2000), "4:LAP 2  BEST 7.50|4:LAP 2  8.00  +0.50");
    SAME(lap(7000), "4:LAP 3  BEST 7.00  3 IN ROW 22.50|4:LAP 3  7.00  -0.50");
    SAME(lap(6500, true), "4:LAP 4  BEST 7.00  3 IN ROW 22.50|4:LAP 4  6.50");
    b.run(3000);
    CHECK(b.t.session.state() == racelogic::State::Idle);
    SAME(lap(4000), "4:LAP 3  BEST 7.00|4:LAP 3  7.00");   // the pass before was doubted
    // The holeshot ends no lap; a doubted one makes the first lap doubted.
    f.holeshot = true;
    CHECK(b.t.session.setFormat(f) && b.t.session.start(b.timerNow(), 0));
    SAME(lap(7000, true), "|");
    SAME(lap(7000), "4:LAP 1|4:LAP 1  7.00");
    SAME(lap(8000), "4:LAP 2  BEST 8.00|4:LAP 2  8.00");
}

// The page knows of laps taken away, kept or given to another: it goes on from there.
static void testSoFar() {
    Base b;
    b.run(500);
    for (const char* f : {"pilot=anna&uid=2,0,0,0,0,1", "pilot=bo&uid=2,0,0,0,0,2", "pilot=anna&show=25", "seats=anna,,,,,,,"}) b.api("POST", f);
    auto say = [&](const std::string& rest, int want = 200, unsigned boot = 7, int32_t upto = 0) {
        const std::string f = "pilot=anna&so_far=" + std::to_string(boot) + "," + std::to_string(b.timerNow() + (uint32_t)upto) + "," + rest;
        const std::string said = b.api("POST", f.c_str(), want);
        CHECK(!b.saved);
        return said;
    };
    auto lap = [&](uint32_t ms) { b.run(ms - 600), b.pass(0), b.run(600); return b.seen(1); };
    auto at = [&](uint32_t ago) { return std::to_string(b.timerNow() - ago); };
    b.pass(0), b.run(600);
    lap(8000), lap(8000);
    SAME(lap(5000), "4:LAP 3  BEST 5.00  3 IN ROW 21.00");
    // That last pass is taken away: the next lap runs from the one before.
    say("2,8000,0,8000,8000," + at(5600) + ",0");
    SAME(lap(4400), "4:LAP 3  BEST 8.00  3 IN ROW 25.40");
    // One before it: the lap that goes on is as it was, with the row broken.
    say("1,9400,0,0,9400," + at(600) + ",0");
    SAME(lap(6000), "4:LAP 2  BEST 6.00");
    // It is doubted; it begins a run.
    say("1,9400,0,0,0," + at(600) + ",1");
    SAME(lap(6000), "4:LAP 2  BEST 9.40");
    say("7,9000,30000,0,0,0,0"), b.run(kShowMs);
    SAME(lap(5000), "");
    SAME(lap(5000), "4:LAP 8  BEST 5.00  3 IN ROW 30.00");
    say("5,5000,30000,4000,0," + at(600) + ",1");   // the last lap broke the row
    lap(5000);
    SAME(lap(5000), "4:LAP 7  BEST 5.00  3 IN ROW 30.00");
    // Twice the same does nothing more.
    for (int i = 0; i < 2; ++i) say("8,5000,30000,0,5000," + at(600) + ",0");
    SAME(lap(6000), "4:LAP 9  BEST 5.00  3 IN ROW 30.00");
    // Refused, with nothing changed: a pass the page has not seen, also one that was too soon to count, and another start.
    const std::string rest = "1,1000,0,0,1000," + at(600) + ",0";
    SAME(say(rest, 409, 7, -1000), "{\"ok\":false,\"error\":\"a newer pass has come\"}");
    SAME(say(rest, 409, 8), "{\"ok\":false,\"error\":\"another start of the timer\"}");
    b.run(1000), b.pass(0), b.run(600);
    say(rest, 409, 7, -1000);
    SAME(lap(5000), "4:LAP 10  BEST 5.00  3 IN ROW 17.60");
    for (const char* bad : {"", "1", "1,2,3,4,5,6", "65536,0,0,0,0,0,0", "1,3600001,0,0,0,0,0", "1,1,10800001,0,0,0,0", "1,1,1,0,0,0,2",
                            "1,1,1,0,0,4294967296,0", "1,1,1,0,0,0,0,0", "-1,1,1,0,0,0,0", "1,1,1,,0,0,0", "1,1,1,0,0,0,0 "}) say(bad, 400);
    SAME(b.api("POST", "pilot=anna&so_far=", 400).substr(0, 41), "{\"ok\":false,\"error\":\"so_far is nine whole");
    // No channel now: the numbers are there once there is one.
    b.api("POST", "seats=,,,,,,,");
    say("20,4000,13000,4000,4000,0,0");
    say("20,4000,13000,4000,4000,0,0&round=5", 409);
    b.api("POST", "seats=anna,,,,,,,"), b.run(1000);
    lap(5000);
    SAME(lap(4500), "4:LAP 21  BEST 4.00  3 IN ROW 13.00");
    // In a round: only what is counted in it.
    racelogic::Format f;
    f.laps = 10, f.holeshot = true, f.minLapDs = 30;
    CHECK(b.t.session.setFormat(f) && b.t.session.start(b.timerNow(), 0));
    const std::string round = "&round=" + at(0);
    b.run(1000);
    SAME(say("0,0,0,0,0,0,0&round=5", 409), "{\"ok\":false,\"error\":\"no such round\"}");
    lap(4000), lap(5000);
    SAME(lap(5000), "4:LAP 2  BEST 5.00");
    say("1,5000,0,0,5000," + at(5600) + ",0" + round);
    SAME(lap(5000), "4:LAP 2  BEST 5.00");
    say("0,0,0,0,0,0,0" + round), b.run(kShowMs);     // the holeshot was the false one
    SAME(lap(5000), "");
    SAME(lap(4000), "4:LAP 1  BEST 4.00");
    say("10,4000,13000,4000,4000," + at(600) + ",0" + round), b.run(kShowMs);   // done
    SAME(lap(5000), "");
    b.t.session.stop(b.timerNow()), b.run(1000);
    say("0,0,0,0,0,0,0" + round, 409);                // over
    // A pass that waits for its round to be known would count twice.
    b.run(5000);
    b.pass(0);
    const uint32_t count = b.a.link.passCount();
    while (b.a.link.passCount() == count) b.a.run(1);
    say("1,5000,0,0,5000," + at(0) + ",0", 409);
}

int main() {
    testUid();
    testFrame();
    testText();
    testPractice();
    testSeats();
    testRound();
    testLateAndRestarts();
    testNewestFirst();
    testNamedBeforeTimer();
    testLossAndTwo();
    testSilent();
    testRoomInPoll();
    testClock();
    testApi();
    testShow();
    testCounting();
    testSoFar();
    testMove();
    printf("test_goggles: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
