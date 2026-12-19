// What the LEDs and buzzer show (src/signals.cpp): priorities, the beep
// setting, and the LED current limit.
#include <stdio.h>
#include <string.h>

#include "signals.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static const uint8_t kPilots[2][3] = {{255, 0, 0}, {0, 255, 0}};

static sig::Look look(bool beep = true, uint8_t brightness = 100) {
    sig::Look l;
    l.brightness = brightness;
    l.idle[0] = 0, l.idle[1] = 0, l.idle[2] = 255;
    l.pilot = kPilots;
    l.pilots = 2;
    l.flashMs = 400;
    l.beep = beep;
    return l;
}

// LED i as RGB.
static void rgb(const sig::Frame& f, int i, int out[3]) {
    out[0] = f.grb[3 * i + 1], out[1] = f.grb[3 * i], out[2] = f.grb[3 * i + 2];
}
static bool all(const sig::Frame& f, int r, int g, int b) {
    for (int i = 0; i < sig::kLeds; ++i) {
        int c[3];
        rgb(f, i, c);
        if (c[0] != r || c[1] != g || c[2] != b) return false;
    }
    return true;
}
static int lit(const sig::Frame& f) {
    int n = 0;
    for (int i = 0; i < sig::kLeds; ++i) n += f.grb[3 * i] || f.grb[3 * i + 1] || f.grb[3 * i + 2];
    return n;
}

static void idleAndErrors() {
    sig::Player p;
    sig::Frame f;
    sig::Status ok;
    CHECK(p.render(1000, look(), ok, f) == 500);
    CHECK(all(f, 0, 0, sig::kMaxLevel) && f.toneHz == 0);
    p.render(1000, look(true, 50), ok, f);
    CHECK(all(f, 0, 0, sig::kMaxLevel / 2));
    p.render(1000, look(true, 0), ok, f);
    CHECK(lit(f) == 0);

    sig::Status s;
    s.offline = true;
    CHECK(sig::topError(s) == sig::Error::Offline);
    p.render(100, look(), s, f);
    CHECK(all(f, sig::kMaxLevel, sig::kMaxLevel * 120 / 255, 0));
    p.render(1100, look(), s, f);
    CHECK(lit(f) == 0);
    s.radioFault = true;
    CHECK(sig::topError(s) == sig::Error::RadioFault);
    p.render(1100, look(), s, f);
    CHECK(all(f, sig::kMaxLevel, 0, 0));
    s.lowBattery = true;
    CHECK(sig::topError(s) == sig::Error::LowBattery);
    p.render(2050, look(), s, f);
    CHECK(all(f, sig::kMaxLevel, 0, 0));
    p.render(2200, look(), s, f);
    CHECK(lit(f) == 0);
    CHECK(f.toneHz == 0);   // errors are silent
}

static void passFlashAndBeep() {
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    s.offline = true;   // a pass shows over an error
    p.pass(1, 10000);
    CHECK(p.render(10050, look(), s, f) == 20);
    CHECK(all(f, 0, sig::kMaxLevel, 0) && f.toneHz == 2700);
    p.render(10200, look(), s, f);
    CHECK(all(f, 0, sig::kMaxLevel, 0) && f.toneHz == 0);   // the beep is shorter than the flash
    p.render(10400, look(), s, f);
    CHECK(!all(f, 0, sig::kMaxLevel, 0));                   // flash over
    p.pass(1, 20000);
    p.render(20050, look(false), s, f);
    CHECK(f.toneHz == 0);   // beep off
    p.pass(7, 30000);       // no colour for slot 7: the first pilot's
    p.render(30010, look(), s, f);
    CHECK(all(f, sig::kMaxLevel, 0, 0));
}

static void race() {
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    p.raceState(0, 0);   // a stop while stopped: nothing
    p.render(10, look(), s, f);
    CHECK(f.toneHz == 0 && all(f, 0, 0, sig::kMaxLevel));

    p.raceState(1, 1000);
    p.render(1010, look(), s, f);
    CHECK(f.toneHz == 2700 && lit(f) == sig::kLeds / 3);
    p.render(1200, look(), s, f);
    CHECK(f.toneHz == 0);
    p.render(1510, look(), s, f);
    CHECK(f.toneHz == 2700 && lit(f) == 2 * sig::kLeds / 3);
    p.render(2010, look(), s, f);
    CHECK(lit(f) == sig::kLeds && all(f, sig::kMaxLevel, 0, 0));
    p.render(2600, look(), s, f);
    CHECK(f.toneHz == 3400 && all(f, 0, sig::kMaxLevel, 0));
    p.pass(0, 2700);   // the start sequence stays over a pass
    p.render(2750, look(), s, f);
    CHECK(all(f, 0, sig::kMaxLevel, 0) && f.toneHz == 3400);
    p.render(1000 + sig::kStartMs, look(), s, f);
    CHECK(!all(f, 0, sig::kMaxLevel, 0) && f.toneHz == 0);

    p.raceState(2, 4000);   // another start (state 2) plays again
    p.render(4010, look(), s, f);
    CHECK(f.toneHz == 2700);
    p.raceState(0, 4100);   // stop cuts the start short
    p.render(4110, look(), s, f);
    CHECK(f.toneHz == 2000 && all(f, sig::kMaxLevel, sig::kMaxLevel, sig::kMaxLevel));
    p.render(4100 + sig::kStopMs, look(), s, f);
    CHECK(f.toneHz == 0 && all(f, 0, 0, sig::kMaxLevel));
    p.raceState(1, 5000);   // without beeps: lights only
    p.render(5010, look(false), s, f);
    CHECK(f.toneHz == 0 && lit(f) == sig::kLeds / 3);
}

static void bootAndReady() {
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    s.offline = true;
    p.boot(0);
    p.render(0, look(), s, f);
    CHECK(lit(f) == 1 && f.toneHz == 0);
    p.render(sig::kBootMs - 1, look(), s, f);
    CHECK(lit(f) == sig::kLeds);
    p.render(sig::kBootMs + 1, look(), s, f);
    CHECK(all(f, sig::kMaxLevel, sig::kMaxLevel * 120 / 255, 0));   // offline pattern after it
    s.offline = false;
    p.ready(5000);
    p.render(5010, look(), s, f);
    CHECK(f.toneHz == 2700);
    p.render(5200, look(), s, f);
    CHECK(f.toneHz == 3400);
    p.render(5300, look(), s, f);
    CHECK(f.toneHz == 0);
    p.ready(6000);
    p.render(6010, look(false), s, f);
    CHECK(f.toneHz == 0);
}

static void selfTest() {
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    p.selfTestBuzzer(0);
    uint16_t seen[3] = {};
    int n = 0;
    uint16_t last = 0;
    for (uint32_t t = 0; t < sig::kTestTonesMs; t += 10) {
        p.render(t, look(false), s, f);   // the beep setting does not silence a test
        if (f.toneHz && f.toneHz != last && n < 3) seen[n++] = f.toneHz;
        last = f.toneHz;
    }
    CHECK(n == 3 && seen[0] == 2000 && seen[1] == 2700 && seen[2] == 3400);
    p.render(sig::kTestTonesMs, look(), s, f);
    CHECK(f.toneHz == 0);

    p.raceState(1, 10000);
    p.selfTestLeds(10000);   // the chase shows over the race lights
    int positions = 0, prev = -1;
    for (uint32_t t = 10000; t < 10000 + sig::kTestChaseMs; t += 50) {
        p.render(t, look(), s, f);
        CHECK(lit(f) == 1);
        int at = -1;
        for (int i = 0; i < sig::kLeds; ++i)
            if (f.grb[3 * i] || f.grb[3 * i + 1] || f.grb[3 * i + 2]) at = i;
        positions += at != prev;
        prev = at;
    }
    CHECK(positions == 2 * sig::kLeds);
}

static void currentLimit() {
    // Whatever is shown, no LED channel goes over kMaxLevel.
    sig::Player p;
    sig::Status s;
    sig::Frame f;
    sig::Look l = look(true, 255);   // out of range: treated as 100
    l.idle[0] = l.idle[1] = l.idle[2] = 255;
    p.boot(0);
    p.pass(0, 1000);
    p.raceState(1, 3000);
    p.raceState(0, 6000);
    p.selfTestLeds(8000);
    for (int e = 0; e < 4; ++e) {
        s.offline = e & 1;
        s.lowBattery = e & 2;
        for (uint32_t t = 0; t < 12000; t += 7) {
            p.render(t, l, s, f);
            for (uint8_t v : f.grb) CHECK(v <= sig::kMaxLevel);
        }
    }
}

int main() {
    idleAndErrors();
    passFlashAndBeep();
    race();
    bootAndReady();
    selfTest();
    currentLimit();
    printf("test_signals: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
