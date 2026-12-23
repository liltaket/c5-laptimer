// What runs by what goes on now (src/power_plan.h), and the GPS now and then
// (src/gps_nap.h).
#include <stdio.h>

#include <initializer_list>

#include "eth_power.h"
#include "gps_nap.h"
#include "gps_nmea.h"
#include "power_plan.h"

static int checks, fails;
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
        }                                                           \
    } while (0)

using plan::Cable;
using plan::Gps;
constexpr int64_t kS = 1000000;

static plan::Facts facts(bool outside, bool resting, bool base) {
    plan::Facts f;
    f.outside = outside, f.resting = resting, f.base = base;
    return f;
}
static bool is(const plan::Parts& p, Gps gps, Cable cable) { return p.gps == gps && p.cable == cable; }

static void theTable() {
    const hw::SavingSettings all;
    CHECK(is(plan::parts(plan::Facts(), all), Gps::On, Cable::Always));   // nothing known yet: nothing saved
    // Outside power first, whatever else is true.
    for (bool rest : {false, true})
        for (bool base : {false, true}) CHECK(is(plan::parts(facts(true, rest, base), all), Gps::On, Cable::Always));
    CHECK(is(plan::parts(facts(false, false, true), all), Gps::NowAndThen, Cable::Seldom));
    CHECK(is(plan::parts(facts(false, true, true), all), Gps::Off, Cable::Seldom));
    // Without a base station the cable is the only way in.
    CHECK(is(plan::parts(facts(false, false, false), all), Gps::NowAndThen, Cable::Often));
    CHECK(is(plan::parts(facts(false, true, false), all), Gps::Off, Cable::Often));

    // Each by its own switch.
    for (bool rest : {false, true}) {
        hw::SavingSettings s;
        s.gpsSleep = false;
        CHECK(is(plan::parts(facts(false, rest, true), s), Gps::On, Cable::Seldom));
        CHECK(plan::savings(plan::parts(facts(false, rest, true), s)) == plan::kCable);
        s = hw::SavingSettings();
        s.ethOff = false;
        for (bool base : {false, true}) CHECK(is(plan::parts(facts(false, rest, base), s), rest ? Gps::Off : Gps::NowAndThen, Cable::Always));
        CHECK(plan::savings(plan::parts(facts(false, rest, true), s)) == plan::kGps);
        s.gpsSleep = false;
        CHECK(plan::savings(plan::parts(facts(false, rest, true), s)) == 0);
    }
    CHECK(plan::savings(plan::parts(facts(false, false, false), all)) == (plan::kGps | plan::kCable));
}

// Steps of 100 ms (the peripheral task's), and how long it was awake.
static int64_t run(gps::Nap& n, int64_t& now, int64_t forUs, Gps want, bool lockedAwake) {
    int64_t awake = 0;
    static bool asleep;
    for (const int64_t end = now + forUs; now < end; now += kS / 10) {
        asleep = n.step(now, want, lockedAwake && !asleep);
        if (!asleep) awake += kS / 10;
    }
    return awake;
}

static void naps() {
    constexpr int64_t kSettle = gps::Nap::kSettleUs, kNap = gps::Nap::kNapUs, kTry = gps::Nap::kTryUs;
    int64_t now = 0;
    {
        gps::Nap n;
        CHECK(run(n, now, 3600 * kS, Gps::On, true) == 3600 * kS);
        CHECK(run(n, now, 60 * kS, Gps::NowAndThen, true) == 0);   // it has the time already
        CHECK(run(n, now, 60 * kS, Gps::On, true) == 60 * kS);     // at once
        CHECK(run(n, now, 60 * kS, Gps::Off, true) == 0);
        CHECK(run(n, now, 3 * kNap, Gps::Off, true) == 0);
        CHECK(run(n, now, 5 * kS, Gps::NowAndThen, true) == 5 * kS);   // from rest: the time first
        CHECK(run(n, now, 60 * kS, Gps::NowAndThen, true) <= kSettle);
    }
    {
        // A fix takes 40 s from the start, then a few seconds after each nap.
        gps::Nap n;
        bool asleep = false;
        int64_t awakeFor = 0, awake = 0, longest = 0, nap = 0;
        for (now = 0; now < 7200 * kS; now += kS / 10) {
            const bool cold = now < 60 * kS;
            asleep = n.step(now, Gps::NowAndThen, !asleep && awakeFor >= (cold ? 40 : 8) * kS);
            awakeFor = asleep ? 0 : awakeFor + kS / 10;
            nap = asleep ? nap + kS / 10 : 0;
            if (nap > longest) longest = nap;
            if (!asleep) awake += kS / 10;
            if (now < 45 * kS) CHECK(!asleep);
        }
        CHECK(longest == kNap);
        CHECK(awake > 7 * 18 * kS && awake < 250 * kS);   // under 4 % of two hours
        CHECK(longest + 60 * kS < nmea::PpsClock::kKeepUs);   // the time is held until it is locked again
    }
    {
        // Indoors: never a fix.
        gps::Nap n;
        now = 0;
        CHECK(run(n, now, kTry - kS, Gps::NowAndThen, false) == kTry - kS);
        CHECK(run(n, now, kNap, Gps::NowAndThen, false) <= kS);
        CHECK(run(n, now, 3600 * kS, Gps::NowAndThen, false) <= 3600 * kS * kTry / (kTry + kNap) + kTry);
        // A lock that comes and goes is none.
        gps::Nap m;
        int64_t awake = 0;
        for (now = 0; now < 120 * kS; now += kS / 10) awake += !m.step(now, Gps::NowAndThen, now / kS % 9 != 0);
        CHECK(awake == 1200);
    }
}

// How the cable is looked for when a base station comes and goes.
static void theCable() {
    using namespace ethpower;
    ethpower::Policy p;
    int64_t now = 0;
    auto go = [&](int64_t forUs, bool base) {
        int64_t on = 0;
        for (const int64_t end = now + forUs; now < end; now += kS / 2) {
            const Cable c = plan::parts(facts(false, false, base), hw::SavingSettings()).cable;
            on += p.step(now, c != Cable::Always, false, c == Cable::Seldom ? kSeldomUs : kAsleepUs) ? kS / 2 : 0;
        }
        return on;
    };
    CHECK(go(kNoLinkUs, true) == kNoLinkUs);
    CHECK(go(kSeldomUs, true) == 0);
    CHECK(go(kProbeUs, true) == kProbeUs);
    CHECK(go(60 * kS, true) == 0);
    CHECK(go(kProbeUs, false) == kProbeUs);   // nobody left to ask: at once
    CHECK(go(kAsleepUs + kProbeUs, false) == kProbeUs);
}

int main() {
    theTable();
    naps();
    theCable();
    printf("test_power_plan: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
