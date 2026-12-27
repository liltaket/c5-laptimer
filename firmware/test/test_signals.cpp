// What the LEDs and buzzer show (src/signals.cpp): what goes over what, that
// every change is soft, the start on its time, passes close together, the
// charge gauge, power saving, the pairing row, the beep setting and the
// current limit.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <initializer_list>

#include "signals.h"

using sig::Scene;

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static const uint8_t kColours[4][3] = {{255, 0, 0}, {0, 255, 0}, {0, 80, 255}, {255, 0, 120}};
constexpr uint32_t kSliceMs = 10;   // the LED task's turns while the timer scans (c5lt.h)

struct Rgb {
    int r, g, b;
};
static Rgb at(const sig::Frame& f, int led) { return {f.grb[3 * led + 1], f.grb[3 * led], f.grb[3 * led + 2]}; }
static Rgb seg(const sig::Frame& f, int k) { return at(f, sig::kRing[k].first); }
static bool dark(const Rgb& c) { return !c.r && !c.g && !c.b; }
static bool dark(const sig::Frame& f) {
    for (uint8_t v : f.grb)
        if (v) return false;
    return true;
}
// Lit segments, counted from the first in order; -1 if one is skipped.
static int lit(const sig::Frame& f) {
    int n = 0;
    for (int k = 0; k < sig::kSegments; ++k)
        if (!dark(seg(f, k))) {
            if (n != k) return -1;
            ++n;
        }
    return n;
}
static bool all(const sig::Frame& f, int r, int g, int b) {
    for (int i = sig::kRing[0].first; i < sig::kLeds; ++i) {
        const Rgb c = at(f, i);
        if (c.r != r || c.g != g || c.b != b) return false;
    }
    return true;
}
// How bright the ring looks, 0-1 or a little more: the root of its light.
static double seen(const sig::Frame& f) {
    double y = 0;
    for (int i = sig::kRing[0].first; i < sig::kLeds; ++i) {
        const Rgb c = at(f, i);
        y += (4.0 * c.r + 10.0 * c.g + 2.0 * c.b) / 16 / 255;
    }
    return sqrt(y / sig::kRingLeds);
}

// The LED task, one turn every kSliceMs, checking every frame: within the
// current limit, LEDs 0-3 dark, and soft (unless hard is set).
struct Sim {
    sig::Player p;
    sig::Status status;
    sig::Look look;
    sig::Frame f;
    uint32_t t = 1000, dueMs = 0;
    bool hard = false;
    double low = 9, high = 0, jump = 0;   // of seen() since mark()

    Sim() {
        look.pilot = kColours;
        look.pilots = 4;
        look.maxLevel = sig::kMaxLevelPoe;
        look.budgetMa = sig::kBudgetMaPoe;
        hard = true;   // the first frame has nothing to come softly from
        turn();
        hard = false;
    }
    void mark() { low = 9, high = 0, jump = 0; }
    void turn() {   // after an event, or when the last frame has had its time
        const sig::Frame last = f;
        const double was = seen(f);
        const uint32_t wait = p.render(t, look, status, f);
        dueMs = t + wait;
        CHECK(wait >= 1 && wait <= 500);
        CHECK(sig::estimateMa(f) <= look.budgetMa);
        if (!hard) {
            for (int i = 0; i < sig::kRing[0].first; ++i) CHECK(dark(at(f, i)));
            // Between two frames no LED's channel moves more than a tenth of
            // the way, as seen, beyond one step; a start, a pass and the
            // pairing row, more.
            const Scene o = p.owner(t, status);
            const double most = o == Scene::SelfTest || o == Scene::PairRow ? 0.25 : quick ? 0.36 : 0.11;
            for (size_t i = 0; i < sizeof f.grb; ++i) {
                if (abs(f.grb[i] - last.grb[i]) <= 1) continue;
                CHECK(fabs(sqrt(f.grb[i] / 255.0) - sqrt(last.grb[i] / 255.0)) <= most);
            }
        }
        const double s = seen(f);
        low = fmin(low, s), high = fmax(high, s), jump = fmax(jump, fabs(s - was));
    }
    bool quick = false;
    void run(uint32_t ms) {
        dueMs = t;   // what happened before this woke the task
        for (const uint32_t end = t + ms; (int32_t)(t - end) < 0;) {
            t += kSliceMs;
            if ((int32_t)(t - dueMs) >= 0) turn();
        }
    }
};

// ---- what goes over what ---------------------------------------------------

// Makes scene s hold, or not.
static void set(Sim& m, Scene s, bool on) {
    switch (s) {
    case Scene::Lab: {
        sig::Lab l;
        l.level = 40;
        for (auto& c : l.rgb) c[0] = 200;
        if (on) m.p.lab(l, m.t);
        else m.p.labOff();
        break;
    }
    case Scene::SelfTest: if (on) m.p.selfTestLeds(m.t); else m.p.selfTestLeds(m.t - sig::kTestWalkMs); break;
    case Scene::LightsOff: m.status.lights = on ? sig::Lights::Off : sig::Lights::All; break;
    case Scene::TurningOff: m.status.turningOff = on; break;
    case Scene::Updating: m.status.updating = on; break;
    case Scene::PairRow: m.status.pairing = on ? sig::Pairing::Row : sig::Pairing::None; break;
    case Scene::PairTried: m.status.pairing = on ? sig::Pairing::Tried : sig::Pairing::None; break;
    case Scene::PairOpen: m.status.pairing = on ? sig::Pairing::Open : sig::Pairing::None; break;
    case Scene::RadioFault: m.status.radioFault = on; break;
    case Scene::Staged: if (on) m.p.raceStaged(m.t + 60000); else m.p.raceCalledOff(m.t); break;
    case Scene::Race: m.p.raceState(on, m.t); break;
    case Scene::LowBattery: m.status.lowBattery = on; break;
    case Scene::Offline: m.status.offline = on; break;
    case Scene::BaseLost: m.status.baseLost = on; break;
    case Scene::Whose:
        m.status.whose = on ? sig::Owner::Coral : sig::Owner::None;
        if (on) m.status.battery = false;   // with no power for the LEDs there is nothing to show
        break;
    case Scene::Charging: m.status.charge = on ? sig::Charge::Charging : sig::Charge::None; break;
    case Scene::Held: m.status.charge = on ? sig::Charge::Held : sig::Charge::None; break;
    case Scene::Paused: m.status.charge = on ? sig::Charge::Paused : sig::Charge::None; break;
    case Scene::Full: m.status.charge = on ? sig::Charge::Full : sig::Charge::None; break;
    case Scene::Idle: m.status.battery = !on; break;
    case Scene::Dark: break;
    }
}
static bool chargeScene(Scene s) { return s >= Scene::Charging && s <= Scene::Full; }
static bool pairScene(Scene s) { return s == Scene::PairRow || s == Scene::PairTried || s == Scene::PairOpen; }
static bool atOnce(Scene s) { return sig::info(s).fadeMs == 0; }
static Scene owner(const Sim& m) { return m.p.owner(m.t, m.status); }

// Every pair, both ways round: the higher takes the ring and the lower does
// not, softly, and what holds then comes back. A blend is never darker than
// both scenes are by themselves.
static void pairs() {
    for (const sig::SceneInfo& a : sig::kScenes)
        for (const sig::SceneInfo& b : sig::kScenes) {
            if (a.scene >= b.scene || b.scene == Scene::Dark) continue;
            if (chargeScene(a.scene) && chargeScene(b.scene)) continue;   // one charge state at a time
            if (pairScene(a.scene) && pairScene(b.scene)) continue;       // and one of pairing
            for (bool higherFirst : {false, true}) {
                if (higherFirst && a.scene == Scene::Staged && b.scene == Scene::Race) continue;   // that start calls the staged one off
                Sim m;
                m.quick = true;   // a race's end shows; the blends are checked below
                m.hard = atOnce(a.scene) || atOnce(b.scene);
                m.status.battery = true;   // so that Dark lies below the pair
                m.status.batPct = 60;
                m.run(1000);
                set(m, higherFirst ? a.scene : b.scene, true);
                m.run(3000);
                CHECK(owner(m) == (higherFirst ? a.scene : b.scene));
                double alone = 9;
                if (!higherFirst) {
                    m.mark();
                    m.run(4000);
                    alone = m.low;
                }
                set(m, higherFirst ? b.scene : a.scene, true);
                CHECK(owner(m) == a.scene);
                m.mark();
                m.run(1400);
                const double during = m.low;
                m.mark();
                m.run(4000);
                // Out of a gauge that is lit in part, the lit part fades faster
                // than the rest comes up: a little less light on the way.
                const double least = a.scene == Scene::Whose && chargeScene(b.scene) ? 0.92 : 0.97;
                if (!higherFirst && !m.hard && a.scene != Scene::SelfTest && a.scene != Scene::TurningOff) CHECK(during >= least * fmin(alone, m.low) - 0.01);
                CHECK(owner(m) == a.scene);
                if (b.scene == Scene::SelfTest) set(m, b.scene, true);   // it ends by itself
                set(m, a.scene, false);
                CHECK(owner(m) == b.scene);
                m.run(3000);
                m.mark();
                m.run(sig::kSwellEveryMs);   // no network and base station lost: dark between two swells
                CHECK(owner(m) == b.scene);
                CHECK(b.scene == Scene::LightsOff || b.scene == Scene::TurningOff ? m.high == 0 : m.high > 0);
            }
        }
}

// What holds when the higher ends, not what held when it began.
static void comesBack() {
    Sim m;
    set(m, Scene::Charging, true);
    m.run(2000);
    set(m, Scene::Updating, true);
    m.run(2000);
    set(m, Scene::Full, true);
    m.run(2000);
    CHECK(owner(m) == Scene::Updating);
    set(m, Scene::Updating, false);
    m.run(3000);
    CHECK(owner(m) == Scene::Full);
    CHECK(all(m.f, 0, 255 * sig::kStillPct / 100, 0));
}

static void warnings() {
    // Not in a race or a staged round; a failed receiver is.
    Sim m;
    m.status.charge = sig::Charge::Full;
    m.status.offline = m.status.lowBattery = true;
    set(m, Scene::Staged, true);
    CHECK(owner(m) == Scene::Staged);
    m.p.raceState(1, m.t);
    CHECK(owner(m) == Scene::Race);
    m.status.radioFault = true;
    CHECK(owner(m) == Scene::RadioFault);
    m.status.radioFault = false;
    m.p.raceState(0, m.t);
    CHECK(owner(m) == Scene::LowBattery);
    m.status.lowBattery = false;
    CHECK(owner(m) == Scene::Offline);

    // The picture below stays between the swells.
    Sim n;
    n.status.charge = sig::Charge::Full;
    n.status.offline = true;
    n.run(4000);
    int amber = 0, green = 0;
    for (int i = 0; i < 800; ++i) {
        n.run(kSliceMs);
        const Rgb c = seg(n.f, 0);
        if (c.r > 200) ++amber;
        if (!c.r && c.g == 255 * sig::kStillPct / 100) ++green;
        CHECK(c.g > 60);
    }
    CHECK(amber > 20 && green > 400);
}

// ---- the base station goes away ------------------------------------------------

// A timer and a base station that polls it every 2 s while it is there.
struct Based : Sim {
    sig::BaseWatch watch;
    uint32_t polls = 0;
    int violet = 0, swells = 0;   // looks with any red and blue but no more green, and how often that began
    void with(bool there, uint32_t ms) {
        bool was = false;
        for (uint32_t i = 0; i < ms; i += 100) {   // leds.cpp looks this often
            if (there && i % 2000 == 0) ++polls;
            status.baseLost = watch.lost(t, polls);
            run(100);
            const Rgb c = seg(f, 0);
            const bool is = c.r > 20 && c.b > 20 && c.g < c.r;
            if (is && !was) ++swells;
            violet += is, was = is;
        }
    }
};

// Whatever the gauge shows: green or white and nothing over it, with a base
// station that is unplugged, or that looks in now and then all night.
static void calmWhileCharging() {
    for (sig::Charge c : {sig::Charge::Charging, sig::Charge::Held, sig::Charge::Paused, sig::Charge::Full}) {
        Based m;
        m.status.charge = c;
        m.status.batPct = 62;
        m.with(true, 120000);
        m.with(false, 11000);
        CHECK(m.status.baseLost);   // it is known, and not shown
        CHECK(owner(m) != Scene::BaseLost);
        m.with(false, 300000);
        for (int i = 0; i < 6; ++i) m.with(true, 90000), m.with(false, 300000);
        CHECK(m.violet == 0);
    }
}

// Without a gauge: three swells when it goes, each time, and then quiet.
static void baseGoesAway() {
    Based m;
    m.with(false, 60000);   // none was ever here
    CHECK(m.swells == 0);
    m.with(true, sig::kBaseStayMs + 4000);
    CHECK(m.swells == 0);
    m.with(false, sig::kBaseGoneMs + sig::kBaseWordMs + 2000);
    CHECK(m.swells == 3);
    CHECK(owner(m) == Scene::Idle);
    m.with(false, 3600000);
    CHECK(m.swells == 3);
    for (int i = 0; i < 6; ++i) m.with(true, 20000), m.with(false, 300000);   // it only looks in
    CHECK(m.swells == 3);
    m.with(true, 300000);
    m.with(false, 60000);
    CHECK(m.swells == 6);

    // With no network either: one swell at a time, the amber one.
    m.status.offline = true;
    m.with(true, 120000);
    m.with(false, 20000);
    CHECK(owner(m) == Scene::Offline);
    m.status.offline = false;

    // Polls that get lost, but not for long, and one that is back at once.
    m.with(true, 120000);
    m.swells = 0;   // amber over blue looked like some
    m.with(false, 8000), m.with(true, 120000);
    CHECK(m.swells == 0);
    m.with(false, sig::kBaseGoneMs + 2000);
    CHECK(owner(m) == Scene::BaseLost);
    m.with(true, 2000);
    CHECK(owner(m) == Scene::Idle);
}

// What somebody has to do something about does lie over the gauge.
static void overTheGauge() {
    for (Scene s : {Scene::Offline, Scene::RadioFault, Scene::LowBattery}) {
        Sim m;
        m.status.charge = sig::Charge::Charging;
        set(m, s, true);
        CHECK(owner(m) == s);
    }
}

// Whose timer it is: the whole ring in the owner's colour, still, over any
// charge and the idle colour, and gone when the timer is alone again.
static void whoseItIs() {
    for (int o = 1; o <= sig::kOwners; ++o)
        for (sig::Charge c : {sig::Charge::None, sig::Charge::Charging, sig::Charge::Held, sig::Charge::Paused, sig::Charge::Full}) {
            Sim m;
            m.status.charge = c;
            m.status.batPct = 40;
            m.status.baseLost = true;
            m.run(3000);
            const Scene alone = owner(m);
            m.status.whose = (sig::Owner)o;
            m.run(2000);
            CHECK(owner(m) == Scene::Whose);
            const uint8_t* rgb = sig::kOwnerRgb[o - 1];
            const Rgb is = seg(m.f, 0);
            CHECK(all(m.f, is.r, is.g, is.b));
            // The colour itself, at what stays lit, or less by the current limit.
            const int most = is.r > is.g ? (is.r > is.b ? is.r : is.b) : (is.g > is.b ? is.g : is.b);
            CHECK(most > 150 && most <= 255 * sig::kStillPct / 100 + 1);
            CHECK(abs(is.r - rgb[0] * most / 255) <= 2 && abs(is.g - rgb[1] * most / 255) <= 2 && abs(is.b - rgb[2] * most / 255) <= 2);
            m.mark();
            m.run(20000);
            CHECK(m.jump == 0);   // still
            m.status.whose = sig::Owner::None;
            CHECK(owner(m) == alone);
            m.run(2000);
            CHECK(owner(m) == alone);
        }

    // Another owner: from the one colour into the other, never dark.
    Sim m;
    m.status.whose = sig::Owner::Blue;
    m.run(2000);
    m.status.whose = sig::Owner::Lime;
    m.mark();
    m.run(1500);
    CHECK(m.low > 0.2 && seg(m.f, 0).g > 150 && !seg(m.f, 0).b);

    // A pass goes over it in its own colour, and then it glows low.
    const double still = seen(m.f);
    m.quick = true;
    m.p.pass(0, m.t);
    m.run(300);
    CHECK(seg(m.f, 0).r > 200 && seg(m.f, 0).g < 20);
    m.run(3000);
    CHECK(seen(m.f) < 0.7 * still && seg(m.f, 0).g > seg(m.f, 0).r && !dark(m.f));
    m.run(sig::kFlyingMs);
    CHECK(fabs(seen(m.f) - still) < 0.01);

    // In a race it is the owner's colour that breathes, and a warning's swell
    // lies over it, not over the gauge that is hidden.
    m.p.raceState(1, m.t);
    m.run(8000);
    CHECK(owner(m) == Scene::Race && seg(m.f, 0).g > seg(m.f, 0).r && !seg(m.f, 0).b);
    m.p.raceState(0, m.t);
    m.run(2000);
    m.status.whose = sig::Owner::Blue;
    m.status.charge = sig::Charge::Charging;
    m.status.offline = true;
    m.run(2000);
    int green = 0, blue = 0;
    for (int i = 0; i < 80; ++i) {
        m.run(100);
        const Rgb c = seg(m.f, 0);
        green += c.g > c.r && c.g > c.b, blue += c.b > c.r && c.b > c.g;
    }
    CHECK(!green && blue > 20);

    // Not on battery, nor before the source is known.
    Sim n;
    n.status.battery = true;
    n.status.whose = sig::Owner::Pink;
    n.run(2000);
    CHECK(owner(n) == Scene::Dark && dark(n.f));
}

// No owner's colour is a signal's, nor two of them alike: every pair is
// a good part of the way from dark to full apart, as seen.
static void ownersDiffer() {
    const uint8_t signals[][3] = {{255, 0, 0}, {0, 255, 0}, {255, 120, 0}, {255, 255, 255}, {140, 0, 255}, {0, 200, 255}};
    const auto apart = [](const uint8_t* a, const uint8_t* b) {
        double sum = 0;
        for (int i = 0; i < 3; ++i) sum += (sqrt(a[i] / 255.0) - sqrt(b[i] / 255.0)) * (sqrt(a[i] / 255.0) - sqrt(b[i] / 255.0));
        return sqrt(sum);
    };
    for (int i = 0; i < sig::kOwners; ++i) {
        for (int j = 0; j < i; ++j) CHECK(apart(sig::kOwnerRgb[i], sig::kOwnerRgb[j]) > 0.35);
        // Red and green, which say the most, twice as far.
        for (const auto& s : signals) CHECK(apart(sig::kOwnerRgb[i], s) > (&s < signals + 2 ? 0.6 : 0.3));
    }
}

// At a glance: get ready is the whole ring, steady; a failed receiver a
// broken ring; the start still shows over it.
static void reds() {
    Sim m;
    set(m, Scene::Staged, true);
    m.run(3000);
    m.mark();
    m.run(5000);
    CHECK(m.low == m.high && lit(m.f) == sig::kSegments);
    CHECK(all(m.f, 255 * sig::kStillPct / 100, 0, 0));
    m.status.radioFault = true;
    m.run(3000);
    for (int k = 0; k < sig::kSegments; ++k) CHECK(dark(seg(m.f, k)) == (k % 2 == 1));
    m.mark();
    m.run(2 * sig::kPulseMs);
    CHECK(m.low > 0.1 && m.high > 1.8 * m.low);
    m.quick = true;
    m.p.raceState(1, m.t);
    m.run(200);
    CHECK(all(m.f, 0, 255, 0));
    m.run(3000);
    CHECK(dark(seg(m.f, 1)) && !dark(seg(m.f, 0)));
}

// ---- pairing -----------------------------------------------------------------

using Row = sig::RowColour;
static void row(Sim& m, Row a, Row b, Row c, Row d) {
    m.status.pairing = sig::Pairing::Row;
    const Row r[4] = {a, b, c, d};
    memcpy(m.status.row, r, sizeof r);
}
// A lit colour of the row, by which channels are on: R, Y, B, W; ? otherwise.
static char named(const sig::Frame& f) {
    const Rgb c = seg(f, 0);
    if (dark(f)) return '-';
    if (!all(f, c.r, c.g, c.b)) return '?';
    if (c.r && c.r == c.g && c.g == c.b) return 'W';
    if (c.b) return c.r || c.g ? '?' : 'B';
    if (!c.g) return 'R';
    return c.g * 3 > c.r && c.g * 3 < c.r * 2 ? 'Y' : '?';   // 120 of 255
}
struct Seen {
    char c;
    uint32_t ms, litMs, beepMs;   // since the start
};
// The row as a user sees and hears it, for ms.
static int watch(Sim& m, uint32_t ms, Seen* out, int most) {
    int n = 0;
    bool was = false;
    for (uint32_t t = 0; t < ms; t += kSliceMs) {
        m.run(kSliceMs);
        const char c = named(m.f);
        const bool on = c != '-', beeps = m.f.toneHz != 0;
        // A light rises from nothing, so its beep may be a frame ahead.
        if ((on || beeps) && !was && n < most) out[n++] = {'-', t + kSliceMs, 0, 0};
        CHECK(!beeps || (m.f.toneHz == 2700 && n));
        if (n) {
            Seen& s = out[n - 1];
            s.litMs += on ? kSliceMs : 0;
            s.beepMs += beeps ? kSliceMs : 0;
            if (s.litMs == 300) s.c = c;
        }
        was = on || beeps;
    }
    return n;
}

// No beep for ms; the brightest it was meanwhile.
static double silent(Sim& m, uint32_t ms) {
    m.mark();
    for (uint32_t t = 0; t < ms; t += kSliceMs) {
        m.run(kSliceMs);
        CHECK(!m.f.toneHz);
        m.high = fmax(m.high, seen(m.f));
    }
    return m.high;
}

static void pairingRow() {
    struct Case { int maxLevel, brightness, budgetMa; bool beep; sig::Charge charge; };
    // PoE by day; USB; the lights turned off and the beep on: the same row.
    for (Case c : {Case{255, 100, 700, false, sig::Charge::Full}, Case{48, 60, 250, false, sig::Charge::None},
                   Case{48, 0, 250, true, sig::Charge::Charging}}) {
        Sim m;
        m.look.maxLevel = (uint8_t)c.maxLevel, m.look.brightness = (uint8_t)c.brightness;
        m.look.budgetMa = (uint16_t)c.budgetMa, m.look.beep = c.beep;
        m.status.charge = c.charge;
        m.run(3000);
        const sig::Frame before = m.f;
        row(m, Row::Yellow, Row::Red, Row::Red, Row::White);
        m.run(kSliceMs);
        m.mark();
        m.run(sig::kRowLeadMs - 80);
        CHECK(dark(m.f) && !m.f.toneHz);   // the row starts from the dark
        if (!c.brightness) CHECK(m.high == 0);
        if (c.beep) m.p.pass(2, m.t), m.p.ready(m.t);   // hidden and silent, then and later
        Seen s[20];
        const int n = watch(m, 3 * sig::kRowTurnMs, s, 20);
        CHECK(n == 12);
        for (int i = 0; i < n; ++i) {
            CHECK(s[i].c == "YRRW"[i % 4]);
            CHECK(abs((int)s[i].litMs - 740) <= 20);
            CHECK(abs((int)s[i].beepMs - (i % 4 ? 80 : 250)) <= 10);
            const int apart = i % 4 ? 1000 : 2000;   // 0.75 s lit and 0.25 s dark; 1.25 s dark after the last
            if (i) CHECK(abs((int)(s[i].ms - s[i - 1].ms) - apart) <= 20);
        }
        CHECK(m.high > 0.45);   // as bright as the current limit lets it be, whatever the settings
        // Stopped in the middle of a colour: what was there comes back, and
        // no more is heard.
        m.run(400);
        CHECK(named(m.f) == 'Y');
        m.status.pairing = sig::Pairing::None;
        silent(m, 3000);
        if (c.charge == sig::Charge::Charging) CHECK(dark(before) && dark(m.f));
        else CHECK(!memcmp(m.f.grb, before.grb, sizeof before.grb));
    }

    // Every colour in every place is told apart from the others.
    for (int a = 0; a < 4; ++a) {
        Sim m;
        row(m, (Row)a, (Row)((a + 1) % 4), (Row)((a + 2) % 4), (Row)((a + 3) % 4));
        m.run(sig::kRowLeadMs - 40);
        m.mark();
        Seen s[4];
        CHECK(watch(m, sig::kRowTurnMs - 500, s, 4) == 4);
        for (int i = 0; i < 4; ++i) CHECK(s[i].c == "RYBW"[(a + i) % 4]);
    }

    // The row's own level is the row's alone: a pass right after it keeps to
    // the brightness setting.
    {
        Sim m;
        m.look.brightness = 4;
        m.run(1000);
        row(m, Row::Red, Row::Red, Row::Red, Row::Red);
        m.run(sig::kRowLeadMs + sig::kRowLitMs + 100);
        CHECK(dark(m.f));
        m.status.pairing = sig::Pairing::None;
        m.p.pass(1, m.t);
        m.mark();
        m.run(1500);
        CHECK(m.high > 0.1 && m.high < 0.25);
    }

    // Another row starts from its first colour, through the dark.
    Sim m;
    row(m, Row::Red, Row::Red, Row::Red, Row::Red);
    m.run(sig::kRowLeadMs + 2300);
    CHECK(named(m.f) == 'R');
    row(m, Row::Blue, Row::White, Row::Blue, Row::White);
    m.run(sig::kRowLeadMs - 80);
    CHECK(dark(m.f));
    m.mark();
    Seen s[4];
    CHECK(watch(m, sig::kRowTurnMs - 500, s, 4) == 4);
    CHECK(s[0].c == 'B' && s[1].c == 'W' && s[0].beepMs > 200 && s[1].beepMs < 100);

    // An update covers it, silently, and it goes on after.
    m.status.updating = true;
    silent(m, 8000);
    m.status.updating = false;
    m.run(sig::kRowTurnMs);
    CHECK(owner(m) == Scene::PairRow);
    m.p.hold();   // dark, so silent
    m.hard = true;
    CHECK(silent(m, 6000) == 0);
    m.status.lights = sig::Lights::Off;   // no power for them
    m.p.fadeIn(m.t);
    CHECK(silent(m, 6000) == 0);
}

static void pairingAround() {
    // Waits to be paired: the scene below, with a white swell now and then.
    Sim m;
    m.status.charge = sig::Charge::Full;
    m.status.pairing = sig::Pairing::Open;
    m.run(4000);
    int white = 0, green = 0;
    for (int i = 0; i < 800; ++i) {
        m.run(kSliceMs);
        const Rgb c = seg(m.f, 0);
        white += c.r > 200 && c.b > 200;
        green += !c.r && !c.b && c.g == 255 * sig::kStillPct / 100;
        CHECK(!m.f.toneHz);
    }
    CHECK(white > 20 && green > 400);
    m.status.lowBattery = true;   // a warning goes before it
    CHECK(owner(m) == Scene::LowBattery);
    // A row ended without a pair: a broken violet ring, under warnings and a race.
    m.status.pairing = sig::Pairing::Tried;
    CHECK(owner(m) == Scene::LowBattery);
    m.status.lowBattery = false;
    CHECK(owner(m) == Scene::PairTried);
    m.run(1000);
    for (int k = 0; k < sig::kSegments; ++k) {
        const Rgb c = seg(m.f, k);
        CHECK(k % 2 ? dark(c) : c.b > c.r && c.r > 0 && !c.g);
    }
    m.p.raceStaged(m.t + 60000);
    CHECK(owner(m) == Scene::Staged);
}

// ---- races and passes --------------------------------------------------------

static void startOnTime() {
    for (uint32_t delay : {0u, 7u, 30u, 60u, 200u, 503u, 2000u, 4711u, 30001u}) {
        for (uint32_t late : {0u, 10u, 90u}) {   // raceState(1) after its time
            Sim m;
            m.quick = true;
            m.hard = delay < sig::kGoMs / 2;   // no time to turn green in: on time before soft
            m.status.charge = sig::Charge::Paused;
            m.run(3000);
            const uint32_t startMs = m.t + delay;
            m.p.raceStaged(startMs);
            m.turn();
            uint32_t greenMs = 0;
            bool told = false;
            while ((int32_t)(m.t - startMs) < 600) {
                m.run(kSliceMs);
                const Rgb c = seg(m.f, 3);
                if (!greenMs && c.g > c.r + c.b / 2) greenMs = m.t;
                // Nothing tells the start before its fade.
                if (delay > 2000 && (int32_t)(m.t - startMs) < -(int32_t)sig::kGoMs / 2 && (int32_t)(m.t - startMs) > 700 - (int32_t)delay)
                    CHECK(all(m.f, 255 * sig::kStillPct / 100, 0, 0));
                if (!told && (int32_t)(m.t - startMs) >= (int32_t)late) told = true, m.p.raceState(1, m.t);
            }
            const int32_t off = (int32_t)(greenMs - startMs);
            CHECK(greenMs && off >= -20 && off <= 30);
            CHECK(all(m.f, 0, 255, 0));   // one start, not two
            m.run(4000);
            CHECK(owner(m) == Scene::Race);
            CHECK(!seg(m.f, 0).r && !seg(m.f, 0).g && seg(m.f, 0).b);
        }
    }
}

static void otherStarts() {
    // LiveTime's: no word before it, green at once.
    Sim m;
    m.quick = true;
    m.status.charge = sig::Charge::Paused;
    m.run(3000);
    m.p.raceState(1, m.t);
    m.run(sig::kGoMs + kSliceMs);
    CHECK(all(m.f, 0, 255, 0));
    // The end: white, then what holds.
    m.run(4000);
    // On a ring green already (full) it still shows: green, a dip, green.
    {
        Sim g;
        g.quick = true;
        g.status.charge = sig::Charge::Full;
        g.run(3000);
        const double before = seen(g.f);
        g.p.raceState(1, g.t);
        g.run(sig::kGoMs + kSliceMs);
        const double up = seen(g.f);
        g.mark();
        g.run(sig::kGoDipAtMs + sig::kGoDipMs - sig::kGoMs);
        CHECK(up > before && g.low < 0.5 * before && g.low > 0.1);
        CHECK(all(g.f, 0, 255, 0));
    }
    m.p.raceState(0, m.t);
    m.run(300);
    Rgb c = seg(m.f, 0);
    CHECK(c.r == c.g && c.g == c.b && c.r > 150);
    m.run(3000);
    CHECK(owner(m) == Scene::Paused);
    m.mark();
    m.p.raceState(0, m.t);   // a stop while stopped: nothing
    m.run(1000);
    CHECK(m.low == m.high);
    // Called off: neither green nor white on the way back.
    m.quick = false;
    m.status.charge = sig::Charge::None;
    m.look.idle[0] = 0, m.look.idle[1] = 0, m.look.idle[2] = 255;
    m.run(2000);
    m.p.raceStaged(m.t + 5000);
    m.run(3000);
    m.p.raceCalledOff(m.t);
    for (int i = 0; i < 600; ++i) {
        m.run(kSliceMs);
        CHECK(seg(m.f, 0).g == 0);
    }
    CHECK(owner(m) == Scene::Idle);
    // LiveTime starts while a round of the timer's own is staged.
    m.p.raceStaged(m.t + 5000);
    m.run(1000);
    m.quick = true;
    m.p.raceState(1, m.t);
    m.run(200);
    CHECK(all(m.f, 0, 255, 0));
    m.run(3500);
    m.mark();
    m.run(3000);   // past the staged start: no second green
    CHECK(m.high < 0.3);
    // Its race over before the staged start: no green then either.
    m.p.raceState(0, m.t);
    m.run(3000);
    m.p.raceStaged(m.t + 6000);
    m.run(1000);
    m.p.raceState(1, m.t);
    m.run(1000);
    m.p.raceState(0, m.t);
    m.run(1500);
    for (int i = 0; i < 500; ++i) {
        m.run(kSliceMs);
        CHECK(owner(m) == Scene::Idle && seg(m.f, 0).g == 0);
    }
}

static void passes() {
    Sim m;
    m.quick = true;
    m.status.charge = sig::Charge::Paused;
    m.run(3000);
    // One: its colour, never darker than the scene on the way in, and softly out.
    m.mark();
    m.p.pass(2, m.t);
    m.run(sig::kPassRiseMs + 2 * kSliceMs);
    CHECK(all(m.f, 0, 80, 255));
    m.run(m.look.flashMs - sig::kPassRiseMs - 4 * kSliceMs);
    CHECK(all(m.f, 0, 80, 255));
    m.run(sig::kPassFallMs + 100);
    // Then the scene in its low glow, for kFlyingMs.
    m.run(2000);
    const int glow = 255 * sig::kGlowPct / 100;
    CHECK(all(m.f, glow, glow, glow));
    CHECK(m.low >= 0.95 * sqrt(sig::kGlowPct / 100.0));
    m.run(sig::kFlyingMs);
    CHECK(seg(m.f, 0).r == seg(m.f, 0).g && seg(m.f, 0).r > 3 * glow);

    // Several at once: each is seen, in turn, and none starts from black.
    m.run(1000);
    m.mark();
    for (uint8_t slot : {0, 1, 2, 3}) m.p.pass(slot, m.t);
    int shown[4] = {}, order = 0;
    for (int i = 0; i < 200; ++i) {
        m.run(kSliceMs);
        for (int s = 0; s < 4; ++s)
            if (all(m.f, kColours[s][0], kColours[s][1], kColours[s][2])) {
                ++shown[s];
                CHECK(s >= order);
                order = s;
            }
    }
    for (int s = 0; s < 4; ++s) CHECK(shown[s] * kSliceMs >= 100);
    CHECK(m.low >= 0.95 * sqrt(sig::kGlowPct / 100.0));

    // A pass 60 ms after another, in its tail, and more than fit.
    m.p.pass(0, m.t), m.run(60), m.p.pass(1, m.t), m.run(400);
    CHECK(all(m.f, 0, 255, 0));
    m.run(200), m.p.pass(2, m.t), m.run(150);
    CHECK(all(m.f, 0, 80, 255));
    for (int i = 0; i < 20; ++i) m.p.pass((uint8_t)(i % 4), m.t);
    m.run(4000);
    CHECK(seen(m.f) < 0.5);
    // A slot without a colour takes the first's.
    m.p.pass(7, m.t), m.run(100);
    CHECK(all(m.f, 255, 0, 0));
    // Hidden by an update, and not shown after it either.
    m.run(2000);
    m.status.updating = true;
    m.run(1000);
    m.p.pass(0, m.t);
    for (int i = 0; i < 300; ++i) {
        m.run(kSliceMs);
        CHECK(seg(m.f, 0).r == 0);
    }
    m.status.updating = false;
    for (int i = 0; i < 100; ++i) {
        m.run(kSliceMs);
        CHECK(seg(m.f, 0).r <= seg(m.f, 0).b);
    }
}

// ---- the scenes ----------------------------------------------------------------

static void gauge() {
    struct { int pct, segments; } cases[] = {{0, 1}, {5, 1}, {11, 1}, {17, 2}, {50, 5}, {62, 6}, {94, 8}, {95, 9}, {100, 9}, {-1, 9}};
    for (auto c : cases) {
        Sim m;
        m.status.charge = sig::Charge::Charging;
        m.status.batPct = (int8_t)c.pct;
        m.run(sig::kBreathMs + 1500);
        CHECK(lit(m.f) == c.segments);
        m.mark();
        for (int i = 0; i < 2 * (int)sig::kBreathMs / 10; ++i) {
            m.run(kSliceMs);
            CHECK(lit(m.f) == c.segments && !seg(m.f, 0).r && !seg(m.f, 0).b);
        }
        CHECK(m.low > 0.35 * m.high && m.low < 0.5 * m.high);   // breathes, never dark
    }
    Sim m;
    m.status.batPct = 50;
    m.status.charge = sig::Charge::Paused;
    m.run(3000);
    m.mark();
    m.run(5000);
    CHECK(m.low == m.high && lit(m.f) == 5 && seg(m.f, 0).r == seg(m.f, 0).g);
    m.status.charge = sig::Charge::Held;   // the same, but the top one breathes
    m.run(3000);
    int lowest = 255;
    for (int i = 0; i < (int)sig::kBreathMs / 10; ++i) {
        m.run(kSliceMs);
        CHECK(seg(m.f, 3).r == 255 * sig::kStillPct / 100);
        lowest = seg(m.f, 4).r < lowest ? seg(m.f, 4).r : lowest;
    }
    CHECK(lowest < 20);
}

// What stands still is the same whole step on every LED, whatever the level,
// and asks for no frames; between steps the LEDs change one by one.
static void wholeSteps() {
    for (int level = 1; level <= 255; ++level) {
        Sim m;
        m.look.maxLevel = (uint8_t)level;
        m.status.charge = sig::Charge::Paused;
        m.run(2000);
        const int want = (int)(level * sig::kStillPct / 100.0 + 0.5);
        CHECK(abs(seg(m.f, 0).r - want) <= 1);
        CHECK(all(m.f, seg(m.f, 0).r, seg(m.f, 0).r, seg(m.f, 0).r));
        CHECK(m.p.render(m.t + 1, m.look, m.status, m.f) == 500);
    }
    Sim m;
    m.look.maxLevel = sig::kNightLevelPoe;
    m.p.raceState(1, m.t);
    m.quick = true;
    m.run(4000);
    m.mark();
    m.run(10 * sig::kBreathMs);
    // The ring's light in the dark moves by a few LEDs' steps at a time, not
    // by all of them at once: that would be 0.4 of itself.
    CHECK(m.jump < 0.12 * m.high);
}

static void levels() {
    // Brightness and daylight glide.
    Sim m;
    m.run(1000);
    m.look.brightness = 10;
    m.run(3000);
    CHECK(seen(m.f) > 0 && seg(m.f, 0).b < 30);
    m.look.brightness = 0;
    m.run(3000);
    CHECK(dark(m.f));
    m.look.brightness = 200;   // as 100
    m.run(3000);
    CHECK(seg(m.f, 0).b == 255 * sig::kStillPct / 100);
    // A new idle colour blends in.
    m.look.idle[0] = 255, m.look.idle[1] = 60, m.look.idle[2] = 0;
    m.mark();
    m.run(1500);
    CHECK(seg(m.f, 0).b == 0 && seg(m.f, 0).r == 255 * sig::kStillPct / 100);
    // USB's lower current limit: everything white.
    for (int mA : {0, 10, 40, 250}) {
        Sim u;
        u.quick = true;
        u.look.budgetMa = 250;
        u.look.maxLevel = 255;
        u.status.charge = sig::Charge::Paused;
        u.p.raceState(1, u.t), u.run(2000), u.p.raceState(0, u.t);
        u.run(300);
        CHECK(u.f.limited && sig::estimateMa(u.f) > 240);
        sig::Frame f;
        u.look.budgetMa = (uint16_t)mA;
        u.p.render(u.t + 10, u.look, u.status, f);
        CHECK(sig::estimateMa(f) <= (mA < sig::kLeds ? sig::kLeds : mA));
    }
}

static void fades() {
    Sim m;
    m.p.hold();
    m.hard = true;
    m.run(500);
    CHECK(dark(m.f));
    m.p.pass(0, m.t);
    m.run(500);
    CHECK(dark(m.f));
    m.run(2000);
    m.hard = false;
    m.p.fadeIn(m.t);
    double last = 0;
    for (uint32_t i = 0; i < sig::kFadeInMs / 10; ++i) {
        m.run(kSliceMs);
        CHECK(seen(m.f) >= last - 0.02);
        last = seen(m.f);
    }
    CHECK(last > 0.1);
    m.p.fadeOut(m.t);
    m.quick = true;
    m.run(sig::kFadeOutMs + 50);
    CHECK(dark(m.f));
    m.p.fadeOut(m.t);   // again: still dark
    m.p.raceState(1, m.t);
    m.run(1000);
    CHECK(dark(m.f));
}

static void updating() {
    Sim m;
    m.status.updating = true;
    m.run(3000);
    double low = 9, high = 0;
    int brightest = -1, moves = 0;
    for (uint32_t i = 0; i < sig::kUpdateTurnMs / 10; ++i) {
        m.run(kSliceMs);
        low = fmin(low, seen(m.f)), high = fmax(high, seen(m.f));
        int top = 0;
        for (int k = 0; k < sig::kSegments; ++k) {
            CHECK(!dark(seg(m.f, k)));
            if (seg(m.f, k).b > seg(m.f, top).b) top = k;
        }
        if (top != brightest) ++moves;
        if (brightest >= 0) CHECK(top == brightest || top == (brightest + 1) % sig::kSegments);
        brightest = top;
    }
    CHECK(moves >= sig::kSegments && moves <= sig::kSegments + 1 && high < 1.5 * low);
    sig::Frame a, b;
    for (uint32_t t = 0; t < 3 * sig::kUpdateTurnMs; t += 60) {   // update mode's slowest steps
        sig::drawUpdating(a, t, 191);
        sig::drawUpdating(b, t + 60, 191);
        CHECK(sig::estimateMa(a) < sig::kBudgetMaPoe && fabs(seen(a) - seen(b)) < 0.05 && !dark(at(a, 9)));
    }
}

static void lightsModes() {
    Sim m;
    m.quick = true;
    m.status.lights = sig::Lights::EventsOnly;
    m.status.charge = sig::Charge::Full;
    m.run(3000);
    CHECK(dark(m.f));
    m.p.pass(1, m.t), m.run(100);
    CHECK(all(m.f, 0, 255, 0));
    m.run(2000);
    CHECK(dark(m.f));
    for (Scene s : {Scene::LowBattery, Scene::RadioFault, Scene::Offline}) {   // one blink in kBlipEveryMs
        set(m, s, true);
        m.run(3000);
        int on = 0;
        for (uint32_t i = 0; i < sig::kBlipEveryMs / 10; ++i) m.run(kSliceMs), on += !dark(m.f);
        CHECK(on > 30 && on * 10 < 2000);
        set(m, s, false);
    }
    m.run(3000);
    m.status.charge = sig::Charge::None;   // the base station's word is no warning
    m.status.baseLost = true;
    for (int i = 0; i < 1000; ++i) {
        m.run(kSliceMs);
        CHECK(dark(m.f));
    }
    m.status.baseLost = false;
    m.p.raceState(1, m.t), m.run(200);
    CHECK(all(m.f, 0, 255, 0));
    m.run(4000);
    CHECK(dark(m.f));
    m.hard = true;
    m.p.pass(1, m.t), m.run(100);
    m.status.lights = sig::Lights::Off;   // at once: the rail may be cut
    m.turn();
    CHECK(dark(m.f));
    m.p.pass(1, m.t), m.p.raceState(0, m.t);
    m.run(1000);
    CHECK(dark(m.f));
}

static void labAndSelfTest() {
    Sim m;
    m.hard = true;
    sig::Lab l;
    l.level = 100;
    for (int i = 0; i < sig::kLeds; ++i) l.rgb[i][0] = (uint8_t)(i * 15), l.rgb[i][1] = 7, l.rgb[i][2] = 255;
    l.level = 51;
    m.p.lab(l, m.t);
    m.turn();
    for (int i = 0; i < sig::kLeds; ++i) {   // exactly as asked, the dark LEDs too
        const Rgb c = at(m.f, i);
        CHECK(c.r == i * 15 * 51 / 255 && c.g == 7 * 51 / 255 && c.b == 51);
    }
    CHECK(m.p.labOn(m.t) && m.p.labLeftMs(m.t) == sig::kLabMs);
    m.run(sig::kLabMs + 1000);
    CHECK(!m.p.labOn(m.t) && owner(m) == Scene::Idle);
    CHECK(dark(at(m.f, 0)));

    m.hard = false;
    m.run(2000);
    m.p.selfTestLeds(m.t);
    for (int k = 0; k < sig::kSegments; ++k) {
        m.run(500);
        CHECK(lit(m.f) == k + 1);
        const Rgb c = seg(m.f, k);
        CHECK(k == 0 ? c.r && !c.g : k % 5 == 0 ? c.g && !c.r : c.r && c.r == c.g);
        m.run(500);
    }
    m.run(1500);
    CHECK(owner(m) == Scene::Idle);
}

static void colours() {
    // A blend of any two colours is never darker nor brighter than both.
    const uint8_t c[][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}, {255, 120, 0}, {140, 0, 255}, {0, 200, 255}, {40, 0, 0}, {0, 0, 0}};
    auto bright = [](const sig::Px& p) {
        double y = 0;
        const double w[3] = {4, 10, 2};
        for (int i = 0; i < 3; ++i) y += w[i] / 16 * pow(p.c[i] / 65535.0, 2);
        return sqrt(y);
    };
    for (auto& a : c)
        for (auto& b : c) {
            const sig::Px pa = sig::px(a), pb = sig::px(b);
            double last = bright(pa);
            for (uint32_t x = 0; x <= 65535; x += 257) {
                const double y = bright(sig::mix(pa, pb, x));
                CHECK(y >= fmin(bright(pa), bright(pb)) - 0.01 && y <= fmax(bright(pa), bright(pb)) + 0.01);
                CHECK(fabs(y - last) < 0.02);
                last = y;
            }
        }
}

static void buzzer() {
    Sim m;
    m.hard = true;   // a pass and a start in the same ms
    auto tone = [&](uint32_t after) { m.run(after); return m.f.toneHz; };
    m.p.pass(0, m.t), m.p.raceState(1, m.t), m.p.ready(m.t);
    CHECK(tone(20) == 0);   // the beep is off
    m.p.selfTestBuzzer(m.t);   // but this is asked for
    CHECK(tone(20) == 2000 && tone(300) == 2700 && tone(300) == 3400 && tone(300) == 0);
    m.look.beep = true;
    m.p.pass(0, m.t);
    CHECK(tone(20) == 2700 && tone(150) == 0);
    m.p.ready(m.t);
    CHECK(tone(20) == 2700 && tone(180) == 3400 && tone(200) == 0);
    m.p.raceState(0, m.t);
    CHECK(tone(20) == 2000 && tone(500) == 0);
    const uint32_t startMs = m.t + 1000;
    m.p.raceStaged(startMs);
    CHECK(tone(980) == 0 && tone(20) == 3400);   // on the start
    m.p.raceState(1, m.t);
    CHECK(tone(400) == 3400 && tone(200) == 0);
}

// The clock comes round after 49.7 days: what has ended stays ended.
static void weeks() {
    Sim m;
    m.hard = true;
    m.look.beep = true;
    m.run(2000);
    const sig::Frame idle = m.f;
    const uint32_t beganMs = m.t;
    m.p.pass(1, m.t), m.p.ready(m.t), m.p.selfTestBuzzer(m.t), m.p.raceState(1, m.t);
    m.run(5000);
    m.p.raceState(0, m.t);
    m.run(5000);
    m.p.selfTestLeds(m.t);
    m.run(sig::kTestWalkMs + 1000);
    m.p.lab(sig::Lab(), m.t);
    m.run(sig::kLabMs + sig::kFlyingMs);
    const uint32_t tookMs = m.t - beganMs;
    for (uint32_t laterMs : {0x80000000u, 0u}) {   // half way round, and all the way
        m.t = beganMs + laterMs;
        while (m.t - (beganMs + laterMs) < tookMs) {
            const uint32_t wait = m.p.render(m.t, m.look, m.status, m.f);
            CHECK(wait == 500 && owner(m) == Scene::Idle && m.f.toneHz == 0);
            CHECK(!memcmp(m.f.grb, idle.grb, sizeof idle.grb));
            m.t += wait;
        }
    }
}

// ---- anything -----------------------------------------------------------------

// Every state and event in any order, close together and far apart, and the
// LED task late now and then. Every frame is within the limit (Sim), and once
// it is over the ring is as one that never saw any of it: nothing stays.
static void anything() {
    static uint32_t dice;
    const auto roll = [](int n) { return dice = dice * 1664525u + 1013904223u, (int)((dice >> 8) % (uint32_t)n); };
    int shown[sig::kSceneCount] = {};
    for (uint32_t seed = 0; seed < 60; ++seed) {
        dice = seed * 2654435761u + 7;
        Sim m;
        m.hard = true;
        m.p.fadeIn(m.t);
        if (seed % 5 == 0) m.t = 0u - 60000;   // the clock comes round meanwhile
        bool race = false, staged = false;     // as the race itself has it
        uint32_t startMs = 0;
        const auto event = [&] {
            sig::Status& st = m.status;
            // In every other run what covers most else stays away.
            const int e = roll(23);
            if (seed % 2 && (e <= 2 || e == 4 || e == 7 || e == 8 || e == 9 || e == 13 || e == 14 || e == 20)) return;
            switch (e) {
            case 0: st.lowBattery = !st.lowBattery; break;
            case 1: st.radioFault = !roll(3); break;
            case 2: st.offline = !st.offline; break;
            case 3: st.baseLost = !st.baseLost; break;
            case 4: st.updating = !roll(4); break;
            case 5: st.battery = !roll(3); break;
            case 6: st.charge = (sig::Charge)roll(5), st.batPct = (int8_t)(roll(102) - 1); break;
            case 7: st.lights = (sig::Lights)roll(3); break;
            case 8: st.whose = (sig::Owner)roll(sig::kOwners + 1); break;
            case 9: st.pairing = (sig::Pairing)roll(4); break;
            case 10: for (auto& c : st.row) c = (sig::RowColour)roll(sig::kRowColours); break;
            case 11: m.look.brightness = (uint8_t)roll(101), m.look.maxLevel = (uint8_t)(1 + roll(sig::kMaxLevelPoe)); break;
            case 12: m.look.budgetMa = roll(2) ? sig::kBudgetMa : sig::kBudgetMaPoe; break;
            case 13: set(m, Scene::Lab, roll(3) == 0); break;
            case 14: if (roll(3) == 0) m.p.selfTestLeds(m.t); else m.p.selfTestBuzzer(m.t); break;
            case 15: m.p.ready(m.t); break;
            case 16: m.p.hold(); if (roll(4)) m.p.fadeIn(m.t); break;
            case 17: if (!race && !staged) staged = true, startMs = m.t + (uint32_t)roll(5000), m.p.raceStaged(startMs); break;
            case 18: if (staged) staged = false, m.p.raceCalledOff(m.t); break;
            case 20: st.turningOff = !roll(3); break;
            case 19: race = !race && !staged, m.p.raceState(race, m.t); break;
            default: for (int n = 1 + roll(12); n; --n) m.p.pass((uint8_t)roll(9), m.t);
            }
        };
        for (int i = 0; i < 300; ++i) {
            event();
            if (roll(3) == 0) continue;   // before the LED task's next turn
            const uint32_t for_ = (uint32_t)(roll(4) ? 10 + roll(400) : roll(6000));
            for (uint32_t gone = 0; gone < for_; gone += 10) {
                if (staged && (int32_t)(m.t - startMs) >= 0) staged = false, race = true, m.p.raceState(1, m.t);
                m.run(10);
                ++shown[(int)owner(m)];
            }
            if (roll(8) == 0) m.t += (uint32_t)roll(700);   // late
        }
        // Over: no race, no lab, and a while without anything.
        if (staged) m.p.raceCalledOff(m.t);
        m.p.raceState(0, m.t);
        m.p.labOff();
        m.p.fadeIn(m.t);
        m.status.pairing = sig::Pairing::None, m.status.offline = false;   // two movements at once: never the same twice
        Sim fresh;
        fresh.hard = true;
        fresh.look = m.look, fresh.status = m.status, fresh.t = m.t;
        fresh.p.fadeIn(fresh.t);
        m.run(sig::kFlyingMs + 5000), fresh.run(sig::kFlyingMs + 5000);   // dimmed that long after the last pass
        CHECK(owner(m) == owner(fresh) && owner(m) != Scene::Race && owner(m) != Scene::Staged);
        m.mark(), fresh.mark();
        m.run(20000), fresh.run(20000);
        CHECK(fabs(m.low - fresh.low) < 0.02 && fabs(m.high - fresh.high) < 0.02);
        CHECK(m.f.toneHz == 0);
    }
    for (int i = 0; i < (int)Scene::Dark; ++i) CHECK(shown[i] > 20);   // it has been everywhere
}

// Whatever moment a wait ends, the next frame of a steady picture is not a
// whole wait late.
static void steadyAgain() {
    for (uint32_t wait : {8u, 20u, 500u, 1700u})
        for (uint32_t ago = 0; ago < 1200; ++ago) {
            const uint32_t w = sig::waitUntilDue(wait, ago, 500);
            CHECK(w >= 1 && w <= wait);                 // never a loop without a wait
            CHECK(ago >= 500 || ago + w <= 500);
            CHECK(w == wait || ago + w == 500);         // and no sooner than it must
        }
    CHECK(sig::waitUntilDue(500, 499, 500) == 1);
}

int main() {
    steadyAgain();
    pairs();
    comesBack();
    warnings();
    calmWhileCharging();
    baseGoesAway();
    overTheGauge();
    whoseItIs();
    ownersDiffer();
    reds();
    pairingRow();
    pairingAround();
    startOnTime();
    otherStarts();
    passes();
    gauge();
    wholeSteps();
    levels();
    fades();
    updating();
    lightsModes();
    labAndSelfTest();
    colours();
    buzzer();
    weeks();
    anything();
    printf("test_signals: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
