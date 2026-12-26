// Lap times for goggles (common/goggles.cpp): the packets, against a grid as
// the goggles keep it, and the laps, from the timer's own passes over the
// simulated link.
#include <stdio.h>
#include <string.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "goggles.h"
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
    void pass(unsigned seat) {
        t.station.addPass((uint8_t)seat, timerNow(), 900);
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
    auto text = [&](uint32_t lap, uint32_t best) { lapText(lap, best, out); return std::string(out); };
    SAME(text(12340, 0), "12.34");
    SAME(text(12340, 11990), "12.34 +0.35");
    SAME(text(11990, 12340), "11.99 -0.35");
    SAME(text(12340, 12340), "12.34 +0.00");
    SAME(text(75004, 74996), "75.00 +0.00");   // the numbers shown add up
    SAME(text(0xFFFFFFFF, 1), "4294967.29 +4294967.29");   // the longest, and as toFixed(2) rounds it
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
    // A lap was taken out, and the best is another.
    b.api("POST", "pilot=anna&best=12000");
    CHECK(!b.saved);
    b.run(9400);
    b.pass(0);
    b.run(600);
    SAME(b.seen(1), "4:10.00 -2.00");
    b.api("POST", "pilot=anna&best=0");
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
                           "\"silent\":[],\"radio\":{\"on\":false,\"sent\":0,\"answered\":0,\"error\":null}}");
    CHECK(!b.g.settings().any());
    for (const char* bad : {"", "row=18", "row=-1", "pilot=anna", "pilot=an na&uid=2,0,0,0,0,1", "pilot=&uid=2,0,0,0,0,1", "pilot=anna&uid=2,0,0",
                            "pilot=anna&phrase=zz", "pilot=anna&test=1", "min_lap=0&max_lap=5", "min_lap=9&max_lap=5", "min_lap=9", "seats=a,b",
                            "seats=,,,,,,,,", "seats=,,,,,,,a\"b", "pilot=0123456789012345678901234&uid=2,0,0,0,0,1", "nonsense=1", "pilot=anna&best=5", "fresh=", "fresh=a,,b", "fresh=a b", "seats=*,*", "seats=**,,,,,,,"}) {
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
    CHECK(s.size() > 700 && s.back() == '}' && s.find("null") == s.rfind("null"));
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
    testMove();
    printf("test_goggles: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
