// For the tests of common/goggles.cpp: the checks, a grid as the goggles keep
// it, and the base station with its link to a simulated timer.
#pragma once

#include <stdio.h>
#include <string.h>

#include <map>
#include <set>
#include <string>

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
