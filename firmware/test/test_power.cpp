// The charger data model and the low-battery cut-off (src/power_logic.cpp).
#include <stdio.h>

#include "power_logic.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using powerlogic::Registers;

static const powerlogic::Context kSet;

static uint8_t batCode(int mv) { return (uint8_t)((mv - 2304) / 20); }

static void registers() {
    CHECK(powerlogic::batteryMv(0) == 2304 && powerlogic::batteryMv(0xE4) == 4304);
    CHECK(powerlogic::busMv(0x80 | 24) == 5000);
    CHECK(powerlogic::chargeMa(0x80 | 10) == 500);
    CHECK(powerlogic::charge(0x00) == hw::Charge::None && powerlogic::charge(0x08) == hw::Charge::Pre);
    CHECK(powerlogic::charge(0x10) == hw::Charge::Fast && powerlogic::charge(0x18) == hw::Charge::Done);
    CHECK(powerlogic::onBattery(0x00) && powerlogic::onBattery(0xE0) && !powerlogic::onBattery(0x20));
    Registers r;
    CHECK(!powerlogic::converted(r));
    r.sys = 1;
    CHECK(powerlogic::converted(r));
}

static void percentCurve() {
    CHECK(powerlogic::percent(2500) == 0 && powerlogic::percent(3300) == 0);
    CHECK(powerlogic::percent(4200) == 100 && powerlogic::percent(4400) == 100);
    CHECK(powerlogic::percent(3810) == 49 && powerlogic::percent(3650) == 19);
    // Not a straight line: flat in the middle, steep at the ends.
    CHECK(powerlogic::percent(3850) - powerlogic::percent(3750) > 15);   // 100 mV mid-way
    CHECK(powerlogic::percent(3450) - powerlogic::percent(3350) < 5);    // 100 mV near empty
    int last = -1;
    for (int mv = 3000; mv <= 4300; mv += 10) {
        int p = powerlogic::percent(mv);
        CHECK(p >= last && p >= 0 && p <= 100);
        last = p;
    }
}

static void gauge() {
    using powerlogic::BatteryGauge;
    const hw::PowerSettings s;   // 1024 mA, 4208 mV
    // The current is taken back out: charging reads high, a load low.
    CHECK(powerlogic::restMv(3900, 1000, 0) == 3800 && powerlogic::restMv(3800, 0, 200) == 3820);
    CHECK(powerlogic::ledBatteryMa(0, 3800) == 0 && powerlogic::ledBatteryMa(250, 3700) == 375);
    // On battery: a dip (the LEDs flashing) does not show; the level falls only.
    BatteryGauge g;
    int first = g.sample(3810, hw::Charge::None, 0, 120, s, true);
    CHECK(first == powerlogic::percent(3822));
    for (int k = 0; k < 3; ++k) g.sample(3700, hw::Charge::None, 0, 120, s, true);
    CHECK(g.shown() < first && g.shown() > powerlogic::percent(3712));   // smoothed, not the dip itself
    int low = g.shown();
    for (int k = 0; k < 3; ++k) g.sample(3810, hw::Charge::None, 0, 120, s, true);
    CHECK(g.shown() == low);   // on battery it does not creep back up
    for (int k = 0; k < 60; ++k) g.sample(3810, hw::Charge::None, 0, 120, s, true);
    CHECK(g.shown() >= first - 1);   // a dip that lasted: back once kJumpPct over, then all the way
    // Charging at 1 A: the reading is 100 mV over rest, so it does not jump up.
    BatteryGauge c;
    CHECK(c.sample(3900, hw::Charge::Fast, 1000, 0, s, false) == powerlogic::percent(3800));
    int before = c.shown();
    for (int k = 0; k < 50; ++k) c.sample(3880, hw::Charge::Fast, 1000, 0, s, false);
    CHECK(c.shown() == before);   // only rises while charging
    // At constant voltage the falling current says how full: the last
    // kCvSpanPct up to 99, then 100 when the charger is done.
    BatteryGauge v;
    CHECK(v.sample(4200, hw::Charge::Fast, 1000, 0, s, false) == 88);
    CHECK(v.sample(4200, hw::Charge::Fast, 640, 0, s, false) == 94);
    CHECK(v.sample(4200, hw::Charge::Fast, 256, 0, s, false) == 99);
    CHECK(v.sample(4208, hw::Charge::Done, 0, 0, s, false) == 100);
    // Set to charge less full: the same climb, up to that voltage's percent,
    // so it does not fall when the charger is done.
    hw::PowerSettings low41 = s;
    low41.fullMv = 4096;
    const int top = powerlogic::percent(4096);
    BatteryGauge w;
    CHECK(top < 100 && w.sample(4090, hw::Charge::Fast, 1000, 0, low41, false) == top - powerlogic::kCvSpanPct);
    CHECK(w.sample(4090, hw::Charge::Fast, 256, 0, low41, false) == top - 1);
    CHECK(w.sample(4096, hw::Charge::Done, 0, 0, low41, false) == top);
    // Unplugged: the voltage settles; the shown level only falls from there.
    for (int k = 0; k < 100; ++k) v.sample(4150, hw::Charge::None, 0, 120, s, true);
    CHECK(v.shown() == powerlogic::percent(4162) && v.shown() < 100);
    // No battery: nothing to show, and the next battery starts afresh.
    CHECK(v.sample(2400, hw::Charge::None, 0, 0, s, false) == -1 && v.shown() == -1);
    CHECK(v.sample(3500, hw::Charge::None, 0, 0, s, true) == powerlogic::percent(3500));
    // A jump the other way (a fresh battery) is shown at once.
    for (int k = 0; k < 60; ++k) v.sample(4000, hw::Charge::None, 0, 0, s, true);
    CHECK(v.shown() >= powerlogic::percent(4000) - 1);   // all the way up, not held short
    // The gauge's percent goes into the description.
    powerlogic::Registers r;
    r.status = 0x00;   // no input: on battery
    r.bat = (uint8_t)((3800 - 2304) / 20);
    r.sys = r.bat;
    powerlogic::Context ctx;
    ctx.batPct.set(42);
    hw::Power p;
    powerlogic::describe(&r, 0, ctx, p);
    CHECK(p.batPct.known && p.batPct.value == 42);
    ctx.batPct = hw::Opt<int>();
    powerlogic::describe(&r, 0, ctx, p);
    CHECK(p.batPct.value == powerlogic::percent(powerlogic::batteryMv(r.bat)));
}

static void describe() {
    hw::Power p;
    powerlogic::describe(nullptr, -1, powerlogic::Context(), p);   // nothing known
    CHECK(!p.poeMv.known && !p.vbusMv.known && !p.batMv.known && !p.faults.known);
    CHECK(p.source == hw::Source::Unknown && p.charge == hw::Charge::Unknown && !p.low);

    powerlogic::describe(nullptr, 46100, kSet, p);
    CHECK(p.poeMv.value == 46100 && p.source == hw::Source::Poe);

    // The board today: PoE, VBUS from it, no battery (BAT near the charge voltage at 0 mA).
    Registers r;
    r.status = 0x20 | 0x18;   // input present, charge done
    r.bus = 0x80 | 26;        // 5200 mV
    r.bat = batCode(4204);
    r.sys = 0;
    r.charge = 0;
    powerlogic::describe(&r, 46100, kSet, p);
    CHECK(p.source == hw::Source::Poe && p.vbusMv.value == 5200 && p.sysMv.value == 2304);
    CHECK(!p.batMv.known && !p.batPct.known && !p.low && p.charge == hw::Charge::Done && p.faults.value == 0);

    // USB, charging a battery.
    r.status = 0x20 | 0x10;
    r.bat = batCode(3844);
    r.charge = 20;
    powerlogic::describe(&r, 900, kSet, p);
    CHECK(p.source == hw::Source::Usb && p.batMv.value == 3844 && p.batPct.known && !p.low);
    CHECK(p.charge == hw::Charge::Fast && p.chargeMa.value == 1000);

    // On battery, low.
    r.status = 0x00;
    r.bat = batCode(3404);
    r.charge = 0;
    r.faults = 0x40;
    powerlogic::describe(&r, 300, kSet, p);
    CHECK(p.source == hw::Source::Battery && !p.vbusMv.known && p.batMv.value == 3404 && p.low);
    CHECK(p.batPct.value == 3 && p.faults.value == 0x40);
    // On battery above the warning level: not low.
    r.bat = batCode(3704);
    powerlogic::describe(&r, 300, kSet, p);
    CHECK(!p.low && p.batPct.value == 28);
    // No input and BAT under 2.5 V: no battery, source unknown.
    r.bat = 0;
    powerlogic::describe(&r, -1, kSet, p);
    CHECK(!p.batMv.known && p.source == hw::Source::Unknown);
}

static void settings() {
    hw::PowerSettings s;
    CHECK(powerlogic::valid(s) && powerlogic::chargeCode(s) == 16 && powerlogic::fullCode(s) == (23 << 2));
    s = {true, 255, 4208};
    CHECK(!powerlogic::valid(s));
    s = {true, 1025, 4208};
    CHECK(!powerlogic::valid(s));
    s = {true, 1024, 3999};
    CHECK(!powerlogic::valid(s));
    s = {true, 1024, 4209};
    CHECK(!powerlogic::valid(s));
    s = powerlogic::stepped({true, 1000, 4100});
    CHECK(s.maxMa == 960 && s.fullMv == 4096 && powerlogic::valid(s));
    CHECK(powerlogic::chargeCode(s) == 15 && powerlogic::fullCode(s) == (16 << 2));
    s = powerlogic::stepped({false, 256, 4000});
    CHECK(s.maxMa == 256 && s.fullMv == 4000 && powerlogic::chargeCode(s) == 0 && powerlogic::fullCode(s) == (10 << 2));

    // The settings, the turn-off and the temperature are reported as given,
    // also with no reading.
    hw::Power p;
    powerlogic::Context c;
    c.settings = {false, 512, 4096};
    c.turningOff = true;
    c.tempC.set(3.5f);
    c.cold = true;
    powerlogic::describe(nullptr, -1, c, p);
    CHECK(!p.settings.charge && p.settings.maxMa == 512 && p.settings.fullMv == 4096 && p.turningOff);
    CHECK(p.tempC.value == 3.5f && p.cold && !p.hot && !p.chargeMa.known && !p.battery.known && !p.tsPct.known);
    CHECK(!p.throttled);
    c.cold = false;
    c.hot = true;
    powerlogic::describe(nullptr, -1, c, p);
    CHECK(p.hot && !p.cold);
    // The charger's own thermal regulation: THERM_STAT, REG0E bit 7.
    powerlogic::Registers r;
    r.bat = 0x80 | 77;   // 3844 mV
    powerlogic::describe(&r, 0, c, p);
    CHECK(p.throttled && p.batMv.value == 3844);
    r.bat = 77;
    powerlogic::describe(&r, 0, c, p);
    CHECK(!p.throttled);
}

// A full battery on outside power looks like none: shown once seen.
static void fullOrMissing() {
    Registers r;
    r.status = 0x20 | 0x18;   // input present, charge done
    r.bus = 0x80 | 26;
    r.bat = batCode(4184);
    r.charge = 0;
    r.ts = 60;
    CHECK(powerlogic::battery(r) == powerlogic::Battery::Unsure);
    hw::Power p;
    powerlogic::Context c;
    powerlogic::describe(&r, 46100, c, p);
    CHECK(!p.battery.known && !p.batMv.known && p.tsPct.known && p.tsPct.value > 48.8f && p.tsPct.value < 48.95f);
    c.batterySeen = true;
    powerlogic::describe(&r, 46100, c, p);
    CHECK(p.battery.value && p.batMv.value == 4184 && p.batPct.known && p.source == hw::Source::Poe);
    // Taking current, or not full: surely fitted. Charging a little: not sure.
    r.status = 0x20 | 0x10;   // fast charge
    r.charge = 1;             // 50 mA
    CHECK(powerlogic::battery(r) == powerlogic::Battery::Unsure);
    r.charge = 2;             // 100 mA
    CHECK(powerlogic::battery(r) == powerlogic::Battery::Fitted);
    r.charge = 0;
    r.bat = batCode(3884);
    CHECK(powerlogic::battery(r) == powerlogic::Battery::Fitted);
    // Running from it.
    r.status = 0x00;
    r.bat = batCode(4184);
    CHECK(powerlogic::battery(r) == powerlogic::Battery::Fitted);
    // Under 2.5 V: none, whatever was seen.
    r.bat = 0;
    CHECK(powerlogic::battery(r) == powerlogic::Battery::Missing);
    powerlogic::describe(&r, 0, c, p);
    CHECK(p.battery.known && !p.battery.value && !p.batMv.known);
}

static void tempGuard() {
    using namespace powerlogic;
    TempGuard g;
    hw::Opt<float> t;
    auto at = [&](float c) {
        t.set(c);
        g.sample(t);
    };
    g.sample(t);   // unknown: as it was
    CHECK(!g.cold() && !g.hot());
    at(kColdStopC);
    CHECK(!g.cold());
    at(kColdStopC - 0.1f);
    CHECK(g.cold());
    at(kColdResumeC - 0.1f);
    CHECK(g.cold());    // held until over the resume level
    g.sample(hw::Opt<float>());
    CHECK(g.cold());
    at(kColdResumeC);
    CHECK(!g.cold());
    at(-10.0f);
    CHECK(g.cold() && !g.hot());
    // Indoors, charging, the chip read 47-58 C: never held off.
    at(58.0f);
    CHECK(!g.cold() && !g.hot());
    at(kHotStopC);
    CHECK(!g.hot());
    at(kHotStopC + 0.1f);
    CHECK(g.hot() && !g.cold());
    at(kHotResumeC + 0.1f);
    CHECK(g.hot());    // held until under the resume level
    g.sample(hw::Opt<float>());
    CHECK(g.hot());
    at(kHotResumeC);
    CHECK(!g.hot());
}

static void guard() {
    powerlogic::LowBatteryGuard g;
    for (int i = 0; i < 9; ++i) CHECK(!g.sample(true, 3200));
    CHECK(g.sample(true, 3200));
    CHECK(g.sample(true, 3200));   // stays tripped while low
    CHECK(!g.sample(true, 3300));  // a good reading resets
    for (int i = 0; i < 9; ++i) CHECK(!g.sample(true, 3299));
    CHECK(!g.sample(false, 3200)); // outside power resets
    for (int i = 0; i < 9; ++i) CHECK(!g.sample(true, 3000));
    CHECK(g.sample(true, 3000));

    powerlogic::LowBatteryGuard h;   // never on outside power, never without a battery
    for (int i = 0; i < 50; ++i) CHECK(!h.sample(false, 3200) && !h.sample(true, 2304));
    powerlogic::LowBatteryGuard k;   // a no-battery reading in between starts over
    for (int i = 0; i < 9; ++i) CHECK(!k.sample(true, 3200));
    CHECK(!k.sample(true, 2400));
    CHECK(!k.sample(true, 3200));

    // Restarts in between: the count carries on where it was.
    powerlogic::LowBatteryGuard run1;
    for (int i = 0; i < 6; ++i) CHECK(!run1.sample(true, 3200));
    powerlogic::LowBatteryGuard run2(run1.count());
    for (int i = 0; i < 3; ++i) CHECK(!run2.sample(true, 3200));
    CHECK(run2.sample(true, 3200));
    CHECK(powerlogic::LowBatteryGuard(-5).count() == 0);   // a count from garbage stays in range
    CHECK(powerlogic::LowBatteryGuard(1000).count() == powerlogic::kCutoffReadings);
}

int main() {
    registers();
    percentCurve();
    gauge();
    describe();
    settings();
    fullOrMissing();
    tempGuard();
    guard();
    printf("test_power: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
