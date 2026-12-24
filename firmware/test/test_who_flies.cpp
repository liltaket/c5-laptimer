// PC tests for who flies (src/who_flies.h), with simulated transmitters,
// flights and Wi-Fi. How analogue video spreads over the channels, and what
// the receiver lets through beside a strong one, is assumed.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <memory>
#include <vector>

#include "flights.h"
#include "who_flies.h"
#include "wide_video.h"

static int checks = 0, fails = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("  FAIL %s (%s:%d)\n", #c, __FILE__, __LINE__); \
        }                                                           \
    } while (0)

namespace {

using flights::Random;
constexpr const uint16_t* kRaceband = channels::kMhz[channels::kRaceband];
const WideVideo digital(27);

struct Drone {
    double mhz;
    bool wide;
    std::vector<float> db;   // over the noise, every millisecond
    double onS = 0;
    double at(double s) const { return s * 1e3 < db.size() ? db[(size_t)(s * 1e3)] : -300; }
};

// One that lies still, on from onS to offS.
Drone still(double mhz, bool wide, double db, double onS, double offS, Random& r) {
    Drone d{mhz, wide, {}, onS};
    flights::Fading fade;
    for (int ms = 0; ms < offS * 1e3; ++ms) d.db.push_back(ms < onS * 1e3 ? -300 : (float)(db + fade.next(r, 0, 3.5)));
    return d;
}

struct Wifi {
    double mid = 0, width = 0, share = 0, db = 0, packetMs = 1;
    double flipS = 0;
    bool on = false;
};

// The timer's rounds: eight seats, then two readings for this.
struct Air {
    std::vector<Drone> drones;
    std::vector<Wifi> wifi;
    who::Watch watch;
    Random r;
    double s = 0;
    explicit Air(uint64_t seed) : r(seed) { watch.start(0); }

    float read(double mhz) {
        double power = 1;
        for (const Drone& d : drones) {
            const double db = d.at(s), off = (mhz - d.mhz) / 9;
            if (db < -40) continue;
            power += pow(10, db / 10) * (d.wide ? digital.read(mhz - d.mhz, r.uniform()) + 1e-4
                                                : pow(10, -std::min(3 * off * off, 38.0) / 10));
        }
        for (Wifi& w : wifi) {
            while (w.flipS < s) {
                w.on = !w.on;
                w.flipS += w.packetMs / 1e3 * (w.on ? r.in(0.5, 1.5) : -log(r.uniform() + 1e-9) * (1 - w.share) / w.share);
            }
            if (w.on && fabs(mhz - w.mid) < w.width / 2 + 3) power += pow(10, w.db / 10);
        }
        return (float)std::min(53.75, 10 * log10(power) - 2.1 + 0.9 * r.gauss());
    }
    void run(double toS) {
        for (; s < toS; s += 1.37e-3)
            for (int i = 0; i < 2; ++i) {
                const uint16_t mhz = watch.next();
                watch.push(mhz, read(mhz), (uint64_t)(s * 1e6));
            }
    }
    who::View view() const { return watch.view((uint64_t)(s * 1e6)); }
    const who::View::Item* on(double mhz) {
        shown = view();
        for (unsigned i = 0; i < shown.count; ++i)
            if (fabs(shown.items[i].mhz - mhz) < find::kAlikeMhz) return &shown.items[i];
        return nullptr;
    }
    who::View shown;
};

void everyChannel() {
    for (bool wide : {false, true})
        for (unsigned i = 0; i < find::kChannels; ++i)
            for (double db : {16.0, 45.0}) {
                Air a(i + 1);
                a.drones.push_back(still(find::channelAt(i), wide, db, 2, 15, a.r));
                a.run(2);
                CHECK(a.view().on && !a.view().count);
                a.run(db < 20 ? 14 : 8.5);
                CHECK(a.view().count == 1 && a.on(find::channelAt(i)));
                CHECK(abs((int)a.shown.items[0].sinceMs - 2000) <= (db < 20 ? 8000 : 2100) && !a.shown.items[0].ago);
            }
}

// Comes, is silent for a while, comes back, and goes.
void comesAndGoes() {
    Air a(7);
    a.drones.push_back(still(5769, false, 30, 3, 20, a.r));
    a.drones.push_back(still(5769, false, 30, 80, 100, a.r));
    a.run(2.5);
    const uint8_t before = a.view().changes;
    a.run(10);
    CHECK(a.view().count == 1 && a.view().changes == (uint8_t)(before + 1));
    a.run(60);
    CHECK(a.view().count == 1 && a.view().items[0].ago >= 39 && a.view().items[0].ago <= 41);
    a.run(90);
    CHECK(a.view().count == 1 && a.view().items[0].ago <= 1 && a.view().changes == (uint8_t)(before + 1));
    a.run(188);
    CHECK(a.view().count == 1);
    a.run(193);
    CHECK(!a.view().count && a.view().changes == (uint8_t)(before + 2));
    a.watch.stop();
    CHECK(!a.view().on && a.view().changes == (uint8_t)(before + 3));
    a.watch.stop();
    CHECK(a.view().changes == (uint8_t)(before + 3));
}

// A race or rest: nobody falls silent while nothing listens.
void pauses() {
    unsigned gone = 0, anew = 0;
    for (int raceS : {60, 100, 180, 900})
        for (int phase = 0; phase < 10; ++phase) {
            Air a(phase + 1);
            const double from = 20 + 0.2 * phase, back = from + raceS + 4;
            a.drones.push_back(still(5769, false, 30, 3, from, a.r));
            a.drones.push_back(still(5769, false, 30, back, back + 3, a.r));
            a.run(from);
            const who::View before = a.view();
            CHECK(before.count == 1);
            a.s += raceS;
            CHECK(a.view().count == 1 && a.view().items[0].ago >= std::min(255, raceS));
            a.run(back);
            gone += !a.view().count;
            a.run(back + 3);
            anew += !a.view().count || a.view().items[0].sinceMs != before.items[0].sinceMs || a.view().changes != before.changes;
        }
    CHECK(!gone && !anew);
    // The silence before it counts together with that after it.
    Air a(3);
    a.drones.push_back(still(5769, false, 30, 3, 10, a.r));
    a.run(60);
    a.s += 300;
    a.run(395);
    CHECK(a.view().count == 1);
    a.run(405);
    CHECK(!a.view().count);
}

// Whoever is near keeps the timer awake; one far off that is only just heard,
// and Wi-Fi, do not.
void keepsAwake() {
    for (double db : {20.0, 30.0, 45.0}) {
        Air a((uint64_t)db);
        a.drones.push_back(still(5769, false, db, 2, 60, a.r));
        a.run(2);
        CHECK(!a.watch.near());
        a.run(12);
        CHECK(a.on(5769));
        while (a.s < 50) {
            a.watch.near();
            a.run(a.s + 5);
            CHECK(a.watch.near());
        }
        a.run(63), a.watch.near();
        a.run(75);
        CHECK(a.on(5769) && !a.watch.near());
    }
    Air far(1);
    far.drones.push_back(still(5880, false, 25, 2, 10, far.r));
    far.drones.push_back(still(5880, false, 7, 10, 90, far.r));
    far.run(11), far.watch.near();
    far.run(80);
    CHECK(far.on(5880) && !far.watch.near());
    Air wifi(2);
    wifi.wifi.push_back({5775, 80, 0.5, 30, 2.0});
    wifi.run(60);
    CHECK(!wifi.watch.near());
    double longest = 0;
    for (uint64_t seed = 1; seed <= 12; ++seed) {
        Air a(seed);
        flights::Options o;
        o.laps = 10;
        a.drones.push_back({5880, false, flights::fly(a.r, o, 1, a.r.in(28, 48)).db, 0});
        const double end = a.drones[0].db.size() / 1e3 - 3;
        a.run(12);
        for (double last = a.s; a.s < end;) {
            a.run(a.s + 1);
            if (a.watch.near()) last = a.s;
            longest = std::max(longest, a.s - last);
        }
    }
    printf("  flying: at most %.0f s without keeping it awake\n", longest);
    CHECK(longest < 240);
}

// At rest, as rest.cpp looks: when it wakes, or -1. reads: how many it took.
double wakes(Air& a, double toS, unsigned looksPerS, long* reads = nullptr) {
    for (; a.s < toS; a.s += 1.0 / looksPerS) {
        const double from = a.s;
        for (unsigned n = who::Watch::glances(looksPerS); n; --n) {
            who::Watch::Glance g;
            do {
                a.s += 137e-6;
                if (reads) ++*reads;
                g = a.watch.glance(a.read(a.watch.glanceAt()), (uint64_t)(a.s * 1e6));
            } while (g == who::Watch::Glance::Again);
            if (g == who::Watch::Glance::Here) return a.s;
        }
        a.s = from;
    }
    return -1;
}

void atRest() {
    // On any channel, new or while it rested before it had listened at all.
    for (unsigned looks : {1u, 2u, 4u, 8u}) {
        std::vector<double> took;
        for (unsigned i = 0; i < find::kChannels; ++i)
            for (bool wide : {false, true})
                for (double db : {22.0, 30.0, 45.0}) {
                    Air a(i + 1);
                    a.drones.push_back(still(find::channelAt(i), wide, db, 12, 40, a.r));
                    const double s = wakes(a, 40, looks);
                    CHECK(s > 12);
                    if (s > 12) took.push_back(s - 12);
                }
        std::sort(took.begin(), took.end());
        printf("  at rest, %u looks a second, %u readings each: wakes after %.1f s, 99 of 100 %.1f, at most %.1f\n", looks,
               who::Watch::glances(looks), took[took.size() / 2], took[took.size() * 99 / 100], took.back());
        CHECK(took.back() < 10);
    }
    // While they fly past.
    std::vector<double> took;
    unsigned never = 0;
    for (uint64_t seed = 1; seed <= 100; ++seed) {
        Air a(seed);
        flights::Options o;
        o.laps = 5;
        a.drones.push_back({5880, false, flights::fly(a.r, o, 20, a.r.in(28, 48)).db, 20});
        wakes(a, 9, 4);   // the quiet levels
        const double s = wakes(a, a.drones[0].db.size() / 1e3, 4);
        if (s < 0) ++never;
        else took.push_back(s);
    }
    printf("  one that flies: %u of 100 never\n", never);
    CHECK(never <= 8);
    // Nor by one far off, or by Wi-Fi.
    Air far(3);
    far.drones.push_back(still(5880, false, 5, 0, 900, far.r));
    CHECK(wakes(far, 900, 4) < 0);
    for (double share : {0.0, 0.1, 0.3, 0.5, 0.7, 0.9}) {
        unsigned woke = 0;
        long reads = 0;
        for (double packetMs : {0.5, 3.0})
            for (double db : {18.0, 35.0}) {
                Air a((uint64_t)(100 * share + db));
                if (share) a.wifi.push_back({5775, 80, share, db, packetMs});
                while (wakes(a, 900, 4, &reads) > 0) ++woke;
            }
        printf("  at rest, Wi-Fi %.0f %% of the time: woke %u times in an hour, %.1f ms of readings a second\n", 100 * share, woke,
               reads * 0.137 / 3600);
        CHECK(!woke);
    }
    // Straight on from listening, and back again.
    Air a(5);
    a.drones.push_back(still(5880, false, 30, 20, 60, a.r));
    a.run(10);
    CHECK(wakes(a, 19, 4) < 0);
    const double s = wakes(a, 40, 4);
    CHECK(s > 20 && s < 26);
    a.run(s + 5);
    CHECK(a.on(5880) && a.watch.near());
}

// Strong beside the timer: nobody on the channels around it.
void neighbours() {
    for (bool wide : {false, true}) {
        for (unsigned i = 0; i < 8; ++i) {
            Air a(i + 20);
            a.drones.push_back(still(kRaceband[i], wide, 52, 1, 15, a.r));
            a.run(15);
            CHECK(a.view().count == 1 && a.on(kRaceband[i]));
        }
        // Two as strong are two.
        for (unsigned i = 0; i < 7; ++i) {
            Air a(i + 40);
            a.drones.push_back(still(kRaceband[i], wide, 35, 1, 15, a.r));
            a.drones.push_back(still(kRaceband[i + 1], wide, 35, 6, 15, a.r));
            a.run(15);
            CHECK(a.view().count == 2 && a.on(kRaceband[i]) && a.on(kRaceband[i + 1]));
        }
    }
}

// Wi-Fi beside the timer, up to 70 % of the time on the air.
void wifi() {
    unsigned seen = 0;
    double hours = 0;
    for (double width : {20.0, 40.0, 80.0})
        for (double share : {0.1, 0.3, 0.5, 0.7})
            for (double db : {15.0, 30.0}) {
                Air a((uint64_t)(width + 100 * share + db));
                a.wifi.push_back({5775, width, share, db, share < 0.4 ? 0.5 : 2.0});
                a.run(60);
                seen += a.view().changes - 1;
                hours += 60 / 3600.0;
            }
    printf("  Wi-Fi up to 70 %% of the time: %u false in %.1f hours\n", seen, hours);
    CHECK(!seen);
}

// Eight on Raceband that come one after the other and fly their laps.
void eightFly() {
    unsigned came = 0, all = 0, right = 0, others = 0;
    std::vector<double> took;
    for (uint64_t seed = 1; seed <= 4; ++seed) {
        Air a(seed);
        double end = 0;
        for (unsigned i = 0; i < 8; ++i) {
            flights::Options o;
            o.waitM = a.r.in(3, 15);
            o.waitS = a.r.in(5, 60);
            o.laps = 6;
            const double onS = a.r.in(3, 60);
            const flights::Flight f = flights::fly(a.r, o, onS, a.r.in(32, 45));
            a.drones.push_back({(double)kRaceband[i], seed % 2 == 0, f.db, onS});
            end = std::max(end, f.db.size() / 1e3);
        }
        std::vector<bool> known(8);
        std::vector<int> wrong;
        while (a.s < end) {
            a.run(a.s + 0.5);
            for (unsigned i = 0; i < 8; ++i)
                if (!known[i] && a.on(kRaceband[i])) known[i] = true, ++came, took.push_back(a.s - a.drones[i].onS);
        }
        all += 8;
        const who::View v = a.view();
        right += v.count;
        for (unsigned k = 0; k < v.count; ++k) {
            bool any = false;
            for (unsigned i = 0; i < 8; ++i) any |= abs(v.items[k].mhz - kRaceband[i]) <= 12;
            others += !any;
        }
    }
    std::sort(took.begin(), took.end());
    printf("  eight that fly: %u of %u came, half within %.1f s, 9 of 10 within %.1f s\n", came, all, took[took.size() / 2],
           took[took.size() * 9 / 10]);
    CHECK(came >= all - 2 && !others && took[took.size() / 2] < 6);
}

void text() {
    char out[who::kJsonCap];
    CHECK(who::json({5768, 33, 4, 81234}, out, sizeof out) &&
          !strcmp(out, "{\"mhz\":5769,\"db\":33,\"ago\":4,\"since\":81234,\"also\":[5760,5765,5771]}"));
    CHECK(!who::json({5768, 33, 4, 81234}, out, 60));   // never cut short
    size_t longest = 0;
    for (uint16_t mhz = channels::kMinMhz; mhz <= channels::kMaxMhz; ++mhz) {
        const size_t n = who::json({mhz, 255, 255, UINT32_MAX}, out, sizeof out);
        CHECK(n);
        longest = std::max(longest, n);
    }
    CHECK(longest < sizeof out - 1);
}

}  // namespace

int main() {
    everyChannel();
    comesAndGoes();
    pauses();
    keepsAwake();
    atRest();
    neighbours();
    wifi();
    eightFly();
    text();
    printf("test_who_flies: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
