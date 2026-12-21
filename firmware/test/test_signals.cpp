// What the LEDs and buzzer show (src/signals.cpp): priorities, the beep
// setting, the charge gauge, the power-saving modes and the LED current
// limit.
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
    sig::Look poe = look();
    poe.maxLevel = sig::kMaxLevelPoe;   // on PoE: brighter
    p.render(1000, poe, ok, f);
    CHECK(all(f, 0, 0, sig::kMaxLevelPoe));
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
    p.selfTestLeds(10000);   // the walk shows over the race lights
    const int M = sig::kMaxLevel;
    for (int k = 0; k < sig::kLeds; ++k) {
        p.render(10000 + (uint32_t)k * sig::kTestStepMs + 10, look(), s, f);
        CHECK(lit(f) == k + 1);   // LEDs 0..k, k at full level, the rest dim
        int c[3];
        rgb(f, k, c);
        if (k == 0) CHECK(c[0] == M && c[1] == 0 && c[2] == 0);
        else if (k % 5 == 0) CHECK(c[0] == 0 && c[1] == M && c[2] == 0);
        else CHECK(c[0] == M && c[1] == M && c[2] == M);
        if (k) {
            rgb(f, k - 1, c);
            CHECK(c[0] <= M / 5 && c[1] <= M / 5 && c[2] <= M / 5);
        }
    }
    p.render(10000 + sig::kTestWalkMs, look(), s, f);
    CHECK(all(f, 0, 0, sig::kMaxLevel));   // then the idle colour again
}

static bool on(const sig::Frame& f, int i) { return f.grb[3 * i] || f.grb[3 * i + 1] || f.grb[3 * i + 2]; }
// Every lit LED green at level.
static bool all9(const sig::Frame& f, int level) {
    for (int i = 0; i < sig::kLeds; ++i) {
        int c[3];
        rgb(f, i, c);
        if (on(f, i) && (c[0] || c[1] != level || c[2])) return false;
    }
    return true;
}

static void chargeGauge() {
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    const int M = sig::kMaxLevel;
    s.charge = sig::Charge::Charging;
    s.batPct = 50;   // 9 of 17
    CHECK(p.render(0, look(), s, f) == 20);   // it fills up from the first LED
    int c[3];
    rgb(f, 0, c);
    CHECK(lit(f) == 1 && c[0] == 0 && c[1] == M && c[2] == 0);
    p.render(sig::kFillMs / 2, look(), s, f);
    CHECK(lit(f) == 5 && on(f, 4) && !on(f, 5));
    for (uint32_t t = sig::kFillMs; t < sig::kFillEveryMs; t += 50) {
        uint32_t wait = p.render(t, look(), s, f);   // then stays lit, all of it at full level
        CHECK(lit(f) == 9 && all9(f, M));
        CHECK(wait == (sig::kFillEveryMs - t < 500 ? sig::kFillEveryMs - t : 500));   // until the next fill
    }
    p.render(sig::kFillEveryMs, look(), s, f);
    CHECK(lit(f) == 1);                       // and fills again
    s.batPct = 0;
    p.render(sig::kFillMs, look(), s, f);
    CHECK(lit(f) == 1);                       // never an empty ring
    s.batPct = 100;
    p.render(sig::kFillMs, look(), s, f);
    CHECK(lit(f) == sig::kLeds);

    s.charge = sig::Charge::Pre;
    s.batPct = 5;
    p.render(sig::kFillMs, look(), s, f);
    rgb(f, 0, c);
    CHECK(lit(f) == 1 && c[0] == M && c[1] == M * 120 / 255);   // amber

    s.charge = sig::Charge::Full;
    s.batPct = 97;
    CHECK(p.render(0, look(), s, f) == 500);
    CHECK(all(f, 0, M, 0));                   // full: the whole ring, steady

    s.charge = sig::Charge::Paused;
    s.batPct = 40;   // 7 of 17
    CHECK(p.render(0, look(), s, f) == 500);
    rgb(f, 0, c);
    CHECK(lit(f) == 7 && c[0] == M && c[1] == M && c[2] == M);

    s.charge = sig::Charge::Cold;
    p.render(500, look(), s, f);
    rgb(f, 0, c);
    CHECK(lit(f) == 7 && c[0] == 0 && c[2] == M);
    p.render(1500, look(), s, f);
    CHECK(lit(f) == 6 && !on(f, 6));          // its top LED blinks

    s.charge = sig::Charge::Charging;
    s.batPct = -1;                            // percent unknown: the whole ring pulses
    p.render(0, look(), s, f);
    CHECK(all(f, 0, M / 5, 0));

    s.offline = true;                         // an error shows over the gauge
    p.render(100, look(), s, f);
    CHECK(all(f, M, M * 120 / 255, 0));
    s.offline = false;
    p.pass(1, 10000);                         // and a pass
    p.render(10010, look(), s, f);
    CHECK(all(f, 0, M, 0) && lit(f) == sig::kLeds);
}

static void lightsModes() {
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    const int M = sig::kMaxLevel;
    s.lights = sig::Lights::EventsOnly;
    CHECK(p.render(1000, look(), s, f) == 500);
    CHECK(lit(f) == 0);                       // no idle colour
    s.charge = sig::Charge::Charging;
    s.batPct = 50;
    p.render(1000, look(), s, f);
    CHECK(lit(f) == 0);                       // no gauge
    p.pass(0, 2000);
    p.render(2010, look(), s, f);
    CHECK(all(f, M, 0, 0));                   // passes still flash
    p.raceState(1, 3000);
    p.render(4600, look(), s, f);
    CHECK(all(f, 0, M, 0));                   // and the start light

    s.lowBattery = true;                      // an error: a blip every kBlipEveryMs
    p.render(10050, look(), s, f);
    CHECK(all(f, M, 0, 0));
    CHECK(p.render(11500, look(), s, f) == 500);
    CHECK(lit(f) == 0);
    CHECK(p.render(14800, look(), s, f) == 200);   // wakes for the next blip
    CHECK(lit(f) == 0);

    s.turningOff = true;                      // turning off shows in any mode but Off
    p.render(20000, look(), s, f);
    CHECK(all(f, M, 0, 0));
    p.render(20500, look(), s, f);
    CHECK(lit(f) == sig::kLeds - sig::kLeds / 2);

    s.lights = sig::Lights::Off;
    p.pass(0, 30000);
    p.raceState(1, 30000);
    CHECK(p.render(30010, look(false), s, f) == 500);   // (beeps would keep it moving)
    CHECK(lit(f) == 0);
    p.selfTestLeds(31000);                    // asked for: shown anyway
    p.render(31000, look(), s, f);
    CHECK(lit(f) == 1);
}

static void lab() {
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    s.offline = true;
    sig::Lab l;
    l.level = 100;
    l.rgb[3][0] = 255;   // LED 3 red, LED 16 white
    l.rgb[16][0] = l.rgb[16][1] = l.rgb[16][2] = 255;
    CHECK(sig::estimateMa(sig::Frame()) == sig::kLeds * sig::kIdleMa);
    p.lab(l, 1000);
    p.pass(0, 1000);   // the lab shows over everything
    p.render(1010, look(true, 30), s, f);   // and over the brightness setting
    int c[3];
    rgb(f, 3, c);
    CHECK(lit(f) == 2 && c[0] == 100 && c[1] == 0 && c[2] == 0);
    rgb(f, 16, c);
    CHECK(c[0] == 100 && c[1] == 100 && c[2] == 100 && !f.limited);
    CHECK(sig::estimateMa(f) == 400 * sig::kChannelMa / 255 + sig::kLeds);
    CHECK(p.labOn(1010) && p.labLeftMs(1010) == sig::kLabMs - 10);

    for (auto& led : l.rgb) led[0] = led[1] = led[2] = 255;   // all white at 255: about 1 A
    l.level = 255;
    p.lab(l, 2000);
    p.render(2000, look(), s, f);
    CHECK(f.limited && sig::estimateMa(f) <= sig::kBudgetMa && sig::estimateMa(f) > sig::kBudgetMa - 10);
    sig::Look poe = look();
    poe.budgetMa = sig::kBudgetMaPoe;
    p.render(2000, poe, s, f);
    CHECK(f.limited && sig::estimateMa(f) <= sig::kBudgetMaPoe && sig::estimateMa(f) > sig::kBudgetMaPoe - 10);
    l.level = 20;   // within the budget: as asked
    p.lab(l, 3000);
    p.render(3000, look(), s, f);
    CHECK(!f.limited && all(f, 20, 20, 20));

    CHECK(!p.labOn(3000 + sig::kLabMs) && p.labLeftMs(3000 + sig::kLabMs) == 0);   // it ends by itself
    p.render(4100 + sig::kLabMs, look(), s, f);
    CHECK(all(f, sig::kMaxLevel, sig::kMaxLevel * 120 / 255, 0));   // back to the offline blink
    p.lab(l, 900000);
    p.labOff();
    CHECK(!p.labOn(900001));
}

static void currentLimit() {
    // Whatever is shown, no LED channel goes over kMaxLevel.
    sig::Player p;
    sig::Status s;
    sig::Frame f;
    sig::Look l = look(true, 255);   // out of range: treated as 100
    l.idle[0] = l.idle[1] = l.idle[2] = 255;
    sig::Look poe = l;
    poe.maxLevel = sig::kMaxLevelPoe;
    sig::Look over = l;
    over.maxLevel = 255;   // out of range: treated as kMaxLevelPoe
    p.boot(0);
    p.pass(0, 1000);
    p.raceState(1, 3000);
    p.raceState(0, 6000);
    p.selfTestLeds(8000);
    for (int e = 0; e < 32; ++e) {
        s.offline = e & 1;
        s.lowBattery = e & 2;
        s.turningOff = e & 4;
        s.charge = (sig::Charge)(e >> 3);
        s.batPct = (int8_t)(e * 7 - 1);
        for (uint32_t t = 0; t < 8000 + sig::kTestWalkMs + 1000; t += 13) {
            p.render(t, l, s, f);
            for (uint8_t v : f.grb) CHECK(v <= sig::kMaxLevel);
            p.render(t, poe, s, f);
            for (uint8_t v : f.grb) CHECK(v <= sig::kMaxLevelPoe);
            p.render(t, over, s, f);
            for (uint8_t v : f.grb) CHECK(v <= sig::kMaxLevelPoe);
        }
    }
}

int main() {
    idleAndErrors();
    passFlashAndBeep();
    race();
    bootAndReady();
    selfTest();
    chargeGauge();
    lightsModes();
    lab();
    currentLimit();
    printf("test_signals: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
