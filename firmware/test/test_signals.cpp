// What the LEDs and buzzer show (src/signals.cpp): priorities, the beep
// setting, the charge gauge, the power-saving modes and the LED current
// limit.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "signals.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static const uint8_t kPilots[2][3] = {{255, 0, 0}, {0, 255, 0}};
static const int kStill = sig::kMaxLevel * sig::kStillPct / 100;   // what stays lit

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
static bool on(const sig::Frame& f, int i) { return f.grb[3 * i] || f.grb[3 * i + 1] || f.grb[3 * i + 2]; }
static bool offRing(const sig::Frame& f) {   // LEDs 0-3 dark
    for (int i = 0; i < sig::kRing[0].first; ++i)
        if (on(f, i)) return false;
    return true;
}
// Every ring LED this colour, and LEDs 0-3 dark.
static bool all(const sig::Frame& f, int r, int g, int b) {
    for (int i = sig::kRing[0].first; i < sig::kLeds; ++i) {
        int c[3];
        rgb(f, i, c);
        if (c[0] != r || c[1] != g || c[2] != b) return false;
    }
    return offRing(f);
}
// Segment k's first LED, and whether all of segment k is lit.
static int seg(int k) { return sig::kRing[k].first; }
static bool segOn(const sig::Frame& f, int k) {
    for (int i = 0; i < sig::kRing[k].count; ++i)
        if (!on(f, sig::kRing[k].first + i)) return false;
    return true;
}
// Lit segments, counted only when they are lit from the first in order and
// LEDs 0-3 are dark; -1 otherwise.
static int lit(const sig::Frame& f) {
    int n = 0;
    while (n < sig::kSegments && segOn(f, n)) ++n;
    for (int k = n; k < sig::kSegments; ++k)
        for (int i = 0; i < sig::kRing[k].count; ++i)
            if (on(f, sig::kRing[k].first + i)) return -1;
    return offRing(f) ? n : -1;
}
static int litLeds(const sig::Frame& f) {
    int n = 0;
    for (int i = 0; i < sig::kLeds; ++i) n += on(f, i);
    return n;
}

static void idleAndErrors() {
    sig::Player p;
    sig::Frame f;
    sig::Status ok;
    CHECK(p.render(1000, look(), ok, f) == 500);
    CHECK(all(f, 0, 0, kStill) && f.toneHz == 0);   // idle: the still level
    p.render(1000, look(true, 50), ok, f);
    CHECK(all(f, 0, 0, sig::kMaxLevel / 2 * sig::kStillPct / 100));
    sig::Look poe = look();
    poe.maxLevel = sig::kMaxLevelPoe;   // on PoE: full by day
    poe.budgetMa = sig::kBudgetMaPoe;
    p.render(1000, poe, ok, f);
    CHECK(all(f, 0, 0, 255 * sig::kStillPct / 100) && !f.limited);
    p.render(1000, look(), ok, f);
    CHECK(!f.limited);
    static const uint8_t kWhites[1][3] = {{255, 255, 255}};
    sig::Look white = poe;              // a white pass at full: held to the budget
    white.pilot = kWhites;
    white.pilots = 1;
    sig::Player q;
    q.pass(0, 2000);
    q.render(2100, white, ok, f);
    CHECK(f.limited && sig::estimateMa(f) <= sig::kBudgetMaPoe && sig::estimateMa(f) > sig::kBudgetMaPoe - 10);
    p.render(1000, look(true, 0), ok, f);
    CHECK(lit(f) == 0);

    // On the battery: dark when nothing happens, but errors, passes and a
    // running race still show.
    sig::Status bat;
    bat.battery = true;
    CHECK(p.render(1000, look(), bat, f) == 500);
    CHECK(lit(f) == 0);
    bat.offline = true;
    p.render(400, look(), bat, f);
    CHECK(all(f, sig::kMaxLevel, sig::kMaxLevel * 120 / 255, 0));
    bat.offline = false;
    q.pass(0, 5000);
    q.render(5100, look(), bat, f);
    CHECK(lit(f) == sig::kSegments);
    sig::Player r;
    r.raceState(1, 0);
    r.render(20000, look(), bat, f);
    CHECK(all(f, 0, 0, kStill));

    sig::Status s;
    s.offline = true;
    CHECK(sig::topError(s) == sig::Error::Offline);
    p.render(400, look(), s, f);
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

    sig::Status b;
    b.baseLost = true;   // a base station gone quiet: violet, one second on, one off
    CHECK(sig::topError(b) == sig::Error::BaseLost);
    p.render(2400, look(), b, f);
    CHECK(all(f, 140 * sig::kMaxLevel / 255, 0, sig::kMaxLevel));
    p.render(3500, look(), b, f);
    CHECK(lit(f) == 0);
    b.charge = sig::Charge::Charging;   // over the gauge
    b.batPct = 50;
    p.render(2400, look(), b, f);
    CHECK(all(f, 140 * sig::kMaxLevel / 255, 0, sig::kMaxLevel));
    b.offline = true;   // under a network fault
    CHECK(sig::topError(b) == sig::Error::Offline);
    b.offline = false;
    b.lights = sig::Lights::EventsOnly;   // on battery: a blip too
    p.render(10400, look(), b, f);
    CHECK(all(f, 140 * sig::kMaxLevel / 255, 0, sig::kMaxLevel));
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
    p.pass(7, 30000);       // no colour for slot 7: the first channel's
    p.render(30100, look(), s, f);
    CHECK(all(f, sig::kMaxLevel, 0, 0));
}

static void race() {
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    p.raceState(0, 0);   // a stop while stopped: nothing
    p.render(10, look(), s, f);
    CHECK(f.toneHz == 0 && all(f, 0, 0, kStill));

    p.raceState(1, 1000);
    p.render(1130, look(), s, f);
    CHECK(f.toneHz == 2700 && lit(f) == sig::kSegments / 3);
    p.render(1200, look(), s, f);
    CHECK(f.toneHz == 0);
    p.render(1630, look(), s, f);
    CHECK(f.toneHz == 2700 && lit(f) == 2 * sig::kSegments / 3);
    p.render(2130, look(), s, f);
    CHECK(lit(f) == sig::kSegments && all(f, sig::kMaxLevel, 0, 0));
    p.render(2600, look(), s, f);
    CHECK(f.toneHz == 3400 && all(f, 0, sig::kMaxLevel, 0));
    p.pass(0, 2700);   // the start sequence stays over a pass
    p.render(2600, look(), s, f);
    CHECK(all(f, 0, sig::kMaxLevel, 0) && f.toneHz == 3400);
    p.render(1000 + sig::kStartMs, look(), s, f);
    CHECK(!all(f, 0, sig::kMaxLevel, 0) && f.toneHz == 0);

    p.raceState(2, 4000);   // another start (state 2) plays again
    p.render(4010, look(), s, f);
    CHECK(f.toneHz == 2700);
    p.raceState(0, 4100);   // stop cuts the start short
    p.render(4200, look(), s, f);
    CHECK(f.toneHz == 2000 && all(f, sig::kMaxLevel, sig::kMaxLevel, sig::kMaxLevel));
    p.render(4100 + sig::kStopMs, look(), s, f);
    CHECK(f.toneHz == 0 && all(f, 0, 0, kStill));   // stopped: steady again
    p.raceState(1, 5000);   // without beeps: lights only
    p.render(5130, look(false), s, f);
    CHECK(f.toneHz == 0 && lit(f) == sig::kSegments / 3);

    // While it runs, the idle colour breathes, over the charge gauge too.
    s.charge = sig::Charge::Charging;
    s.batPct = 30;
    const uint32_t hold = sig::kBreathMs - sig::kBreathDipMs;
    const uint32_t base = 4 * sig::kBreathMs;   // start of a breath cycle, after the start light
    for (uint32_t t = base; t < base + hold; t += 50) {
        uint32_t wait = p.render(t, look(false), s, f);
        CHECK(all(f, 0, 0, kStill));
        CHECK(wait <= base + hold - t);
    }
    p.render(base + hold + sig::kBreathDipMs / 2, look(false), s, f);
    CHECK(all(f, 0, 0, (int)(kStill * powf(sig::kBreathLow, 2.2f) + 0.5f)));
    p.pass(1, 20000);   // passes flash over it at full level
    p.render(20100, look(false), s, f);
    CHECK(all(f, 0, sig::kMaxLevel, 0));
    s.offline = true;   // and errors
    p.render(22400, look(false), s, f);
    CHECK(all(f, sig::kMaxLevel, sig::kMaxLevel * 120 / 255, 0));
    s.offline = false;
    p.raceState(0, 30000);
    p.render(30000 + sig::kStopMs, look(false), s, f);
    CHECK(lit(f) == 3);   // stopped: back to the gauge
}

static void bootAndReady() {
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    s.offline = true;
    p.hold();                     // at start: dark until the fade-in
    CHECK(p.render(0, look(), s, f) == 500);
    CHECK(litLeds(f) == 0 && f.toneHz == 0);
    p.pass(0, 100);
    p.render(200, look(), s, f);
    CHECK(litLeds(f) == 0);       // nothing, not even a pass
    // Then everything fades in, eased: never down, nothing outside the ring.
    p.fadeIn(1000);
    sig::Status idle;
    int last = 0;
    for (uint32_t t = 1000; t <= 1000 + sig::kFadeInMs; t += 10) {
        CHECK(p.render(t, look(), idle, f) == (t < 1000 + sig::kFadeInMs ? sig::kFrameMs : 500));
        int c[3];
        rgb(f, seg(0), c);
        CHECK(offRing(f) && c[2] >= last && c[2] <= kStill);
        last = c[2];
    }
    p.render(1000, look(), idle, f);
    CHECK(litLeds(f) == 0);
    p.render(1000 + sig::kFadeInMs / 2, look(), idle, f);
    CHECK(lit(f) == sig::kSegments && !all(f, 0, 0, kStill));
    p.render(1000 + sig::kFadeInMs, look(), idle, f);
    CHECK(all(f, 0, 0, kStill));
    p.render(4400, look(), s, f);
    CHECK(all(f, sig::kMaxLevel, sig::kMaxLevel * 120 / 255, 0));   // the offline pattern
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
    for (int k = 0; k < sig::kSegments; ++k) {
        p.render(10000 + (uint32_t)k * sig::kTestStepMs + 10, look(), s, f);
        CHECK(lit(f) == k + 1);   // segments 0..k, k at full level, the rest dim
        int c[3];
        rgb(f, seg(k), c);
        if (k == 0) CHECK(c[0] == M && c[1] == 0 && c[2] == 0);
        else if (k % 5 == 0) CHECK(c[0] == 0 && c[1] == M && c[2] == 0);
        else CHECK(c[0] == M && c[1] == M && c[2] == M);
        if (k) {
            rgb(f, seg(k - 1), c);
            CHECK(c[0] <= M / 5 && c[1] <= M / 5 && c[2] <= M / 5);
        }
    }
    p.render(20000, look(), s, f);   // after it (and outside a breath's dip)
    CHECK(all(f, 0, 0, kStill));     // the race's idle colour again
}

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
    const int M = sig::kMaxLevel, G = M * sig::kStillPct / 100;   // the gauge stays lit: the still level
    s.charge = sig::Charge::Charging;
    s.batPct = 50;   // 5 of 9 segments
    const uint32_t hold = sig::kBreathMs - sig::kBreathDipMs;
    int c[3];
    for (uint32_t t = 0; t < hold; t += 50) {
        uint32_t wait = p.render(t, look(), s, f);   // lit, steady, most of the time
        CHECK(lit(f) == 5 && all9(f, G));
        CHECK(wait == (hold - t < 500 ? hold - t : 500));   // asleep until the dip
    }
    int lowest = G;
    for (uint32_t t = hold; t < sig::kBreathMs; t += 10) {   // then a soft dip and back
        CHECK(p.render(t, look(), s, f) == 20);
        rgb(f, seg(0), c);
        CHECK(lit(f) == 5 && c[0] == 0 && c[2] == 0 && all9(f, c[1]));
        if (c[1] < lowest) lowest = c[1];
    }
    CHECK(lowest == (int)(G * powf(sig::kBreathLow, 2.2f) + 0.5f));
    p.render(sig::kBreathMs, look(), s, f);
    CHECK(all9(f, G));
    s.batPct = 0;
    p.render(0, look(), s, f);
    CHECK(lit(f) == 1);                       // never an empty ring
    s.batPct = 100;
    p.render(0, look(), s, f);
    CHECK(lit(f) == sig::kSegments);

    s.charge = sig::Charge::Pre;
    s.batPct = 5;
    p.render(0, look(), s, f);
    rgb(f, seg(0), c);
    CHECK(lit(f) == 1 && c[0] == G && c[1] == G * 120 / 255);   // amber

    s.charge = sig::Charge::Full;
    s.batPct = 97;
    CHECK(p.render(0, look(), s, f) == 500);
    CHECK(all(f, 0, G, 0));                   // full: the whole ring, steady

    s.charge = sig::Charge::Paused;
    s.batPct = 40;   // 4 of 9
    CHECK(p.render(0, look(), s, f) == 500);
    rgb(f, seg(0), c);
    CHECK(lit(f) == 4 && c[0] == G && c[1] == G && c[2] == G);

    s.charge = sig::Charge::Cold;
    p.render(500, look(), s, f);
    rgb(f, seg(0), c);
    CHECK(lit(f) == 4 && c[0] == 0 && c[2] == G);
    p.render(1500, look(), s, f);
    CHECK(lit(f) == 3);                       // its top segment blinks

    s.charge = sig::Charge::Hot;              // the same in orange
    p.render(500, look(), s, f);
    rgb(f, seg(0), c);
    CHECK(lit(f) == 4 && c[0] == G && c[1] == G * 50 / 255 && c[2] == 0);
    p.render(1500, look(), s, f);
    CHECK(lit(f) == 3);

    s.charge = sig::Charge::Charging;
    s.batPct = -1;                            // percent unknown: the whole ring breathes
    p.render(sig::kBreathMs - sig::kBreathDipMs / 2, look(), s, f);
    CHECK(all(f, 0, (int)(G * powf(sig::kBreathLow, 2.2f) + 0.5f), 0));

    s.offline = true;                         // an error shows over the gauge
    p.render(400, look(), s, f);
    CHECK(all(f, M, M * 120 / 255, 0));
    s.offline = false;
    p.pass(1, 10000);                         // and a pass
    p.render(10100, look(), s, f);
    CHECK(all(f, 0, M, 0) && lit(f) == sig::kSegments);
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
    p.render(2100, look(), s, f);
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
    CHECK(lit(f) == sig::kSegments - 500 * sig::kSegments / 1000);

    s.lights = sig::Lights::Off;
    p.pass(0, 30000);
    p.raceState(1, 30000);
    CHECK(p.render(30010, look(false), s, f) == 500);   // (beeps would keep it moving)
    CHECK(lit(f) == 0);
    p.selfTestLeds(31000);                    // asked for: shown anyway
    p.render(31000, look(), s, f);
    CHECK(lit(f) == 1);
}

static void updating() {
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    s.updating = true;
    s.baseLost = true;   // hidden while updating
    s.offline = true;
    s.radioFault = true;
    s.lowBattery = true;
    int first = -1, second = -1;
    CHECK(p.render(0, look(false), s, f) == sig::kFrameMs);
    CHECK(offRing(f) && litLeds(f) > 0 && litLeds(f) < sig::kLeds - sig::kRing[0].first);
    for (int i = sig::kRing[0].first; i < sig::kLeds; ++i) {
        int c[3];
        rgb(f, i, c);
        if (on(f, i)) {
            CHECK(c[0] == 0 && c[2] >= c[1]);   // cyan, never red/amber/violet
            if (first < 0) first = i;
        }
    }
    p.render(sig::kUpdateSpinMs / 2, look(false), s, f);
    CHECK(offRing(f) && litLeds(f) > 0);
    for (int i = sig::kRing[0].first; i < sig::kLeds; ++i)
        if (on(f, i)) {
            second = i;
            break;
        }
    CHECK(first != second);   // moves round the ring
    s.lights = sig::Lights::EventsOnly;   // still visible in EventsOnly
    p.render(100, look(false), s, f);
    CHECK(litLeds(f) > 0);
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
    CHECK(litLeds(f) == 2 && c[0] == 100 && c[1] == 0 && c[2] == 0);   // LED 3 too: the lab is raw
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
    CHECK(!f.limited && litLeds(f) == sig::kLeds && f.grb[0] == 20 && f.grb[3 * sig::kLeds - 1] == 20);

    CHECK(!p.labOn(3000 + sig::kLabMs) && p.labLeftMs(3000 + sig::kLabMs) == 0);   // it ends by itself
    p.render(4400 + sig::kLabMs, look(), s, f);
    CHECK(all(f, sig::kMaxLevel, sig::kMaxLevel * 120 / 255, 0));   // back to the offline blink
    p.lab(l, 900000);
    p.labOff();
    CHECK(!p.labOn(900001));
}

static void transitions() {
    // Blinks fade in and out, eased and by perceived brightness, never
    // snapping between off and full.
    sig::Player p;
    sig::Frame f;
    sig::Status s;
    const int M = sig::kMaxLevel;
    s.offline = true;
    int c[3], last = -1;
    for (int32_t t = 0; t <= sig::kRiseMs; t += 5) {   // rising, never down
        p.render(2000 + t, look(), s, f);
        rgb(f, seg(0), c);
        CHECK(c[0] >= last);
        last = c[0];
    }
    p.render(2000 + sig::kRiseMs / 2, look(), s, f);   // half way: an eighth or so, not half
    rgb(f, seg(0), c);
    CHECK(c[0] == (int)(M * powf(0.5f, 2.2f) + 0.5f));
    p.render(2000 + 1000 - sig::kFallMs / 2, look(), s, f);
    rgb(f, seg(0), c);
    CHECK(c[0] == (int)(M * powf(0.5f, 2.2f) + 0.5f));
    p.render(2000 + 999, look(), s, f);
    rgb(f, seg(0), c);
    CHECK(c[0] <= 1);
    s.offline = false;

    p.pass(0, 10000);   // a pass rises fast, holds, then fades over its last 2/5
    int steps = 0;
    last = 0;
    for (uint32_t t = 0; t < 400; t += 2) {
        p.render(10000 + t, look(), s, f);
        rgb(f, seg(0), c);
        steps += c[0] != last;
        if (t >= 30 && t <= 240) CHECK(c[0] == M);
        last = c[0];
    }
    CHECK(steps > 10);   // many small steps, not one jump down
}

static void smoother() {
    // A change of frame, a change of state too, eases over about kSmoothMs.
    sig::Smoother sm;
    sig::Frame f;
    sm.apply(f, 0);
    uint32_t now = 10000;   // a long still spell first: the first step is still small
    int last = 0, steps = 0;
    bool moving = true;
    while (moving && now < 20000) {
        sig::Frame target;
        target.grb[30] = 200;
        moving = sm.apply(target, now);
        CHECK(target.grb[30] > last || !moving);
        CHECK(target.grb[30] <= 200);
        if (now == 10000) CHECK(target.grb[30] <= 200 / 2);
        if (now - 10000 >= sig::kSmoothMs) CHECK(target.grb[30] >= 180);
        last = target.grb[30];
        now += sig::kFrameMs;
        ++steps;
    }
    CHECK(last == 200 && steps >= 5 && steps < 30);
    sig::Frame dark;   // and back down the same way
    sm.apply(dark, now);
    CHECK(dark.grb[30] >= 100 && dark.grb[30] < 200);
    sm.reset();        // reset snaps the next frame from dark
    sig::Frame fromDark;
    fromDark.grb[30] = 200;
    sm.apply(fromDark, now + sig::kFrameMs);
    CHECK(fromDark.grb[30] > 0 && fromDark.grb[30] <= 200 / 2);
}

static void currentLimit() {
    // Whatever is shown, no channel goes over the level and the estimated
    // current stays within the budget, the lab's frame too.
    sig::Player p;
    sig::Status s;
    sig::Frame f;
    sig::Look l = look(true, 255);   // out of range: treated as 100
    l.idle[0] = l.idle[1] = l.idle[2] = 255;
    sig::Look poe = l;
    poe.maxLevel = sig::kMaxLevelPoe;
    poe.budgetMa = sig::kBudgetMaPoe;
    sig::Lab lab;
    for (auto& led : lab.rgb) led[0] = led[1] = led[2] = 255;
    lab.level = 255;
    p.pass(0, 1000);
    p.raceState(1, 3000);
    p.raceState(0, 6000);
    p.selfTestLeds(8000);
    const uint32_t end = 8000 + sig::kTestWalkMs + 1000;
    const int kStates = 8 * ((int)sig::Charge::Full + 1);   // each charge look with each error mix
    for (int e = 0; e < kStates; ++e) {
        s.offline = e & 1;
        s.lowBattery = e & 2;
        s.turningOff = e & 4;
        s.charge = (sig::Charge)(e >> 3);
        s.batPct = (int8_t)(e * 7 % 102 - 1);
        if (e == kStates - 1) p.lab(lab, end - 500);
        for (uint32_t t = 0; t < end; t += 13) {
            p.render(t, l, s, f);
            CHECK(sig::estimateMa(f) <= sig::kBudgetMa);
            for (int i = 0; i < 3 * sig::kLeds && t < end - 500; ++i) CHECK(f.grb[i] <= sig::kMaxLevel);
            p.render(t, poe, s, f);
            CHECK(sig::estimateMa(f) <= sig::kBudgetMaPoe);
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
    updating();
    lab();
    transitions();
    smoother();
    currentLimit();
    printf("test_signals: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
