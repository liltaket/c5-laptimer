// The charger data model and the low-battery cut-off (src/power_logic.cpp).
#include <stdio.h>

#include "power_logic.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using powerlogic::Registers;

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
    CHECK(powerlogic::percent(3850) == 50 && powerlogic::percent(4200) == 100 && powerlogic::percent(4400) == 100);
    CHECK(powerlogic::percent(3650) == 15);
    int last = -1;
    for (int mv = 3000; mv <= 4300; mv += 10) {
        int p = powerlogic::percent(mv);
        CHECK(p >= last && p >= 0 && p <= 100);
        last = p;
    }
}

static void describe() {
    hw::Power p;
    powerlogic::describe(nullptr, -1, p);   // nothing known
    CHECK(!p.poeMv.known && !p.vbusMv.known && !p.batMv.known && !p.faults.known);
    CHECK(p.source == hw::Source::Unknown && p.charge == hw::Charge::Unknown && !p.low);

    powerlogic::describe(nullptr, 46100, p);
    CHECK(p.poeMv.value == 46100 && p.source == hw::Source::Poe);

    // The board today: PoE, VBUS from it, no battery (BAT near the charge voltage at 0 mA).
    Registers r;
    r.status = 0x20 | 0x18;   // input present, charge done
    r.bus = 0x80 | 26;        // 5200 mV
    r.bat = batCode(4204);
    r.sys = 0;
    r.charge = 0;
    powerlogic::describe(&r, 46100, p);
    CHECK(p.source == hw::Source::Poe && p.vbusMv.value == 5200 && p.sysMv.value == 2304);
    CHECK(!p.batMv.known && !p.batPct.known && !p.low && p.charge == hw::Charge::Done && p.faults.value == 0);

    // USB, charging a battery.
    r.status = 0x20 | 0x10;
    r.bat = batCode(3844);
    r.charge = 20;
    powerlogic::describe(&r, 900, p);
    CHECK(p.source == hw::Source::Usb && p.batMv.value == 3844 && p.batPct.known && !p.low);
    CHECK(p.charge == hw::Charge::Fast);

    // On battery, low.
    r.status = 0x00;
    r.bat = batCode(3404);
    r.charge = 0;
    r.faults = 0x40;
    powerlogic::describe(&r, 300, p);
    CHECK(p.source == hw::Source::Battery && !p.vbusMv.known && p.batMv.value == 3404 && p.low);
    CHECK(p.batPct.value == 3 && p.faults.value == 0x40);
    // On battery above the warning level: not low.
    r.bat = batCode(3704);
    powerlogic::describe(&r, 300, p);
    CHECK(!p.low && p.batPct.value == 21);
    // No input and BAT under 2.5 V: no battery, source unknown.
    r.bat = 0;
    powerlogic::describe(&r, -1, p);
    CHECK(!p.batMv.known && p.source == hw::Source::Unknown);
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
}

int main() {
    registers();
    percentCurve();
    describe();
    guard();
    printf("test_power: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
