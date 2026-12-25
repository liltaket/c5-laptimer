// PC test: signals as bad as they come through the timer's whole chain - a
// fake radio, the scan (scan_core.h), the LapRF core and the pass finder - and
// against what really was flown. Random, from numbers that can be repeated:
//
//   test_rough_signal [flights of each kind] [first flight] [part of a kind's name]
//
// Each kind is shown beside the same flights without what it adds. Judged is
// only what must hold for any signal at all: times in order, at least a minimum
// lap apart, none from before the seat's channel was its pilot's or from the
// future. And, from 40 flights on, passes lost, false or double, where a limit
// is given.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "detect.h"
#include "flights.h"
#include "laprf_usb.h"
#include "scan_core.h"

static int checks = 0, fails = 0;
static void check(bool good, const char* what, int line) {
    ++checks;
    if (good) return;
    ++fails;
    printf("  FAIL %s (%s:%d)\n", what, __FILE__, line);
}
#define CHECK(c) check((c), #c, __LINE__)

namespace {

using flights::Flight;
using flights::Random;
const uint16_t kRaceband[8] = {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917};
constexpr double kNoiseDb = -3;

struct Pilot {
    uint16_t mhz = 0;
    Flight flight;
    double shift = 0;   // dB
    double at(double t) const {
        const long ms = (long)(t * 1000);
        return ms < 0 || ms >= (long)flight.db.size() ? -200 : flight.db[(size_t)ms] + shift;
    }
};

// What goes wrong with the readings.
struct Rough {
    double burstsPerS = 0, burstMs = 0, burstDb = 40;   // Wi-Fi: every channel
    double stuckPerS = 0, stuckMs = 0;                  // the reading stays what it was
    double jumpsPerS = 0;                               // one reading of anything
    double failPart = 0;                                // dumps that give nothing
    double holesPerS = 0, holeMsFrom = 0, holeMsTo = 0;   // the scan stands still
    double topDb = 200;                                 // the receiver is saturated
    double leakDb = 200;                                // a neighbour, so much weaker
    double noiseDb = 1;
};

struct Radio : scan::RadioPort {
    const std::vector<Pilot>* pilots = nullptr;
    Rough rough;
    Random random{1};
    double t = 0;              // seconds of the flights
    uint64_t us = 0, fromUs = 0;
    int mhz = 0;
    double burstEnd = 0, stuckEnd = 0, last[6000] = {};
    void hop(int m, int) override { mhz = m; }
    bool check() override { return true; }
    int gainMax() override { return 64; }
    bool measure(float* db, uint32_t* tUs) override {
        us += 110;
        t = (double)(us - fromUs) / 1e6;
        *tUs = (uint32_t)us;
        const double dt = 1e-3 / 8;
        if (rough.failPart > 0 && random.uniform() < rough.failPart) return false;
        double p = pow(10, kNoiseDb / 10);
        for (const Pilot& a : *pilots) {
            const int off = abs(a.mhz - mhz);
            if (off > 80) continue;
            p += pow(10, (a.at(t) - (off < 10 ? 0 : off < 45 ? rough.leakDb : rough.leakDb + 12)) / 10);
        }
        if (rough.burstsPerS > 0) {
            if (t >= burstEnd && random.uniform() < rough.burstsPerS * dt) burstEnd = t + rough.burstMs / 1e3 * random.in(0.3, 1);
            if (t < burstEnd) p += pow(10, rough.burstDb / 10);
        }
        double v = std::min(rough.topDb, 10 * log10(p) + rough.noiseDb * random.gauss());
        if (rough.jumpsPerS > 0 && random.uniform() < rough.jumpsPerS * dt) v = random.in(-20, 70);
        if (rough.stuckPerS > 0) {
            if (t >= stuckEnd && random.uniform() < rough.stuckPerS * dt) stuckEnd = t + rough.stuckMs / 1e3 * random.in(0.3, 1);
            if (t < stuckEnd) v = last[mhz];
        }
        *db = (float)(last[mhz] = v);
        return true;
    }
};

struct Got {
    uint16_t mhz;
    double t, told;   // seconds of the flights
};

struct Port : laprf::Port {
    scan::Core* scan = nullptr;
    bool write(const uint8_t*, size_t) override { return true; }
    void frequencies(const uint16_t* mhz) override { scan->setFrequencies(mhz); }
};

// The timer around it all, as timing.cpp has it.
struct Timer {
    Radio radio;
    scan::Core scan{radio, scan::kDefaultGain, true};
    Port port;
    laprf::Core core{port};
    std::unique_ptr<detect::Detector> detector{new detect::Detector()};
    std::vector<Got> got;
    static Timer* self;

    Timer(const std::vector<Pilot>& pilots, detect::Mode mode, uint64_t fromUs, uint64_t seed, const Rough& rough) {
        self = this;
        radio.pilots = &pilots;
        radio.rough = rough;
        radio.random = Random(seed);
        radio.us = radio.fromUs = fromUs;
        port.scan = &scan;
        scan.onSample = [](unsigned slot, uint16_t rssi, uint32_t at) {
            const uint64_t now = self->radio.us;
            self->core.sample((uint8_t)slot, rssi, now - (uint32_t)((uint32_t)now - at));
        };
        core.onPass = [](uint8_t slot, uint64_t us, uint16_t) {
            const uint64_t from = self->radio.fromUs;
            self->got.push_back({self->scan.frequency(slot), ((double)us - (double)from) / 1e6, (double)(self->radio.us - from) / 1e6});
        };
        core.setFinder(detector.get());
        core.begin(fromUs, true, 5800, 2300, true);
        detector->begin();
        detector->setMode(mode);
        for (unsigned i = 1; i < 8; ++i) seat(i, false, kRaceband[i], 2300);
        seat(0, false, kRaceband[0], 2300);
    }
    void seat(unsigned i, bool on, uint16_t mhz, float threshold) {
        uint8_t f[128];
        const size_t n = laprf::rfSetupFrame((uint8_t)(i + 1), on, mhz, threshold, -1, f, sizeof f);
        core.injectFrame(f, n, radio.us);
    }
    void run(double untilS, bool race = false) {
        double hole = 0;
        while (radio.t < untilS) {
            const uint64_t before = radio.us;
            scan.cycle((uint32_t)radio.us);
            const Rough& r = radio.rough;
            if (r.holesPerS > 0 && radio.random.uniform() < r.holesPerS * 1e-3) hole = radio.random.in(r.holeMsFrom, r.holeMsTo);
            radio.us += 60 + (uint64_t)(hole * 1000);
            hole = 0;
            if (radio.us - before < 200) radio.us = before + 200;
            radio.t = (double)(radio.us - radio.fromUs) / 1e6;
            core.tick(radio.us);
            detector->tick(radio.us, !race, false);
        }
    }
};
Timer* Timer::self;

struct Sum {
    int gates = 0, missed = 0, extra = 0, twice = 0, flights = 0;
    std::vector<double> off;   // ms
    double part(double p) {
        if (off.empty()) return 0;
        std::sort(off.begin(), off.end());
        return off[(size_t)(p * (double)(off.size() - 1))];
    }
};

void score(const std::vector<Pilot>& pilots, const std::vector<Got>& got, Sum& s) {
    for (const Pilot& p : pilots) {
        std::vector<double> mine;
        for (const Got& g : got)
            if (g.mhz == p.mhz) mine.push_back(g.t);
        std::vector<int> of(mine.size(), -1);
        for (double gate : p.flight.gates) {
            int best = -1;
            for (size_t i = 0; i < mine.size(); ++i)
                if (of[i] < 0 && fabs(mine[i] - gate) < 1 && (best < 0 || fabs(mine[i] - gate) < fabs(mine[(size_t)best] - gate))) best = (int)i;
            ++s.gates;
            if (best < 0) ++s.missed;
            else of[(size_t)best] = 0, s.off.push_back(fabs(mine[(size_t)best] - gate) * 1000);
        }
        for (size_t i = 0; i < mine.size(); ++i) {
            if (of[i] >= 0) continue;
            bool again = false;
            for (double gate : p.flight.gates) again |= fabs(mine[i] - gate) < 2.5;
            ++(again ? s.twice : s.extra);
        }
    }
}

// What must hold for any signal.
void sane(const std::vector<Got>& got) {
    for (size_t i = 0; i < got.size(); ++i) {
        CHECK(got[i].t <= got[i].told + 1e-6);
        CHECK(got[i].t >= 0);
        for (size_t k = 0; k < i; ++k)
            if (got[k].mhz == got[i].mhz) CHECK(got[i].t - got[k].t >= 0.999);
    }
}

// Straight past the timer at one speed, again and again.
Flight straight(Random& r, double speed, double nearM, double peakDb, int laps, double lapS) {
    Flight f;
    flights::Fading fading;
    const double from = lapS * 0.8;
    for (int ms = 0; ms < (from + laps * lapS) * 1000; ++ms) {
        const double t = ms / 1e3;
        int k = (int)floor((t - from) / lapS + 0.5);
        k = std::max(0, std::min(laps - 1, k));
        const double along = std::min(45.0, fabs(t - from - k * lapS) * speed);
        const double d = flights::distance(nearM, along);
        f.db.push_back((float)(flights::levelAt(peakDb, d) + fading.next(r, along < 45 ? speed : 5, d)));
    }
    for (int k = 0; k < laps; ++k) f.gates.push_back(from + k * lapS);
    f.gateDb = flights::levelAt(peakDb, nearM);
    return f;
}

// Round and round a small room: the signal hardly falls between two laps.
// uneven: not always as near.
Flight room(Random& r, int laps, double lapS, bool uneven = false) {
    Flight f;
    flights::Fading fading;
    const double nearM = r.in(0.4, 0.8), farM = nearM * r.in(2.2, 3), peakDb = r.in(30, 40);
    double near = nearM;
    for (int ms = 0, lap = 0; ms < laps * lapS * 1000; ++ms) {
        if (uneven && ms >= lap * lapS * 1000) near = nearM * r.in(1, 1.7), ++lap;
        const double d = near + (farM - near) * (1 + cos(2 * M_PI * ms / 1e3 / lapS)) / 2;
        f.db.push_back((float)(flights::levelAt(peakDb, d) + fading.next(r, 4, d)));
    }
    for (int k = 0; k < laps; ++k) f.gates.push_back((k + 0.5) * lapS);
    f.gateDb = flights::levelAt(peakDb, nearM);
    return f;
}

constexpr int kLeast = 40;   // flights, for the limits: one bad flight can be a few passes

struct Kind {
    const char* name;
    std::function<void(Random&, std::vector<Pilot>&, Rough&)> make;
    std::function<void(Timer&, Random&, const std::vector<Pilot>&, float (*)(const Pilot&))> fly;   // null: just on
    // Most passes lost, and false or double, in 1000: a little over the worst
    // of 390 flights in four lots. -1: only shown, known to be bad.
    int lost[3], none[3];
};

std::vector<Pilot> course(Random& r, unsigned n, int laps = 6) {
    std::vector<Pilot> pilots(n);
    for (unsigned i = 0; i < n; ++i) {
        flights::Options o;
        o.laps = laps;
        pilots[i].mhz = kRaceband[n == 2 ? 2 + i : i];
        pilots[i].flight = flights::fly(r, o, r.in(0.5, 4), r.in(28, 42));
    }
    return pilots;
}

float levelFor(const Pilot& p) { return (float)std::max(900.0, std::min(3800.0, (p.flight.gateDb + p.shift + 10 - 8) * 64)); }

const std::vector<Kind> kKinds = {
    {"as it should be", [](Random& r, std::vector<Pilot>& p, Rough&) { p = course(r, 1); }, nullptr, {10, 20, 10}, {120, 30, 30}},
    {"eight at once", [](Random& r, std::vector<Pilot>& p, Rough& g) { p = course(r, 8), g.leakDb = 32; }, nullptr, {8, 12, 8}, {120, 30, 30}},
    {"Wi-Fi, 2 ms bursts", [](Random& r, std::vector<Pilot>& p, Rough& g) { p = course(r, 1), g.burstsPerS = 40, g.burstMs = 2; }, nullptr, {-1, -1, -1}, {-1, -1, -1}},
    {"Wi-Fi, 10 ms bursts", [](Random& r, std::vector<Pilot>& p, Rough& g) { p = course(r, 1), g.burstsPerS = 10, g.burstMs = 10; }, nullptr, {-1, -1, -1}, {-1, -1, -1}},
    {"readings that jump", [](Random& r, std::vector<Pilot>& p, Rough& g) { p = course(r, 1), g.jumpsPerS = 20; }, nullptr, {10, 25, 10}, {120, 30, 35}},
    {"readings that stick", [](Random& r, std::vector<Pilot>& p, Rough& g) { p = course(r, 1), g.stuckPerS = 3, g.stuckMs = 80; }, nullptr, {10, 20, 10}, {120, 30, 30}},
    {"one dump in five fails", [](Random& r, std::vector<Pilot>& p, Rough& g) { p = course(r, 1), g.failPart = 0.2; }, nullptr, {10, 20, 10}, {120, 30, 30}},
    {"holes of 20-90 ms", [](Random& r, std::vector<Pilot>& p, Rough& g) { p = course(r, 1), g.holesPerS = 2, g.holeMsFrom = 20, g.holeMsTo = 90; }, nullptr, {10, 20, 10}, {120, 30, 35}},
    {"holes of 110-400 ms", [](Random& r, std::vector<Pilot>& p, Rough& g) { p = course(r, 1), g.holesPerS = 0.3, g.holeMsFrom = 110, g.holeMsTo = 400; }, nullptr, {-1, -1, -1}, {-1, -1, -1}},
    {"saturated 12 dB under", [](Random& r, std::vector<Pilot>& p, Rough& g) { p = course(r, 1), g.topDb = p[0].flight.gateDb - 12, p[0].flight.gateDb -= 12; }, nullptr, {-1, -1, -1}, {-1, -1, -1}},
    {"all noise, nobody flies", [](Random&, std::vector<Pilot>& p, Rough& g) { p.resize(1), p[0].mhz = kRaceband[0], p[0].flight.db.assign(60000, -200), p[0].flight.gateDb = 25, g.noiseDb = 6; }, nullptr, {-1, -1, -1}, {0, 0, 0}},
    {"a neighbour hovers", [](Random& r, std::vector<Pilot>& p, Rough& g) {
         p = course(r, 2);
         Pilot& h = p[1];
         flights::Fading fade;
         const double m = r.in(0.4, 2);
         for (float& v : h.flight.db) v = (float)(flights::levelAt(42, m) + fade.next(r, 0.4, 3.5));
         h.flight.gates.clear();
         h.mhz = 0;   // nobody counts it
         h.mhz = kRaceband[3];
         g.leakDb = 32;
     }, nullptr, {-1, 60, -1}, {-1, 70, -1}},
    {"walking pace, 1-3 m/s", [](Random& r, std::vector<Pilot>& p, Rough&) { p.resize(1), p[0].mhz = kRaceband[0], p[0].flight = straight(r, r.in(1, 3), r.in(0.5, 2), r.in(30, 42), 5, 25); }, nullptr, {-1, -1, -1}, {-1, -1, -1}},
    {"very fast, 35-60 m/s", [](Random& r, std::vector<Pilot>& p, Rough&) { p.resize(1), p[0].mhz = kRaceband[0], p[0].flight = straight(r, r.in(35, 60), r.in(0.5, 2), r.in(30, 42), 8, 6); }, nullptr, {3, 3, 3}, {3, 3, 3}},
    {"laps of 2 s", [](Random& r, std::vector<Pilot>& p, Rough&) { p.resize(1), p[0].mhz = kRaceband[0], p[0].flight = straight(r, r.in(12, 20), r.in(0.5, 1), r.in(30, 42), 12, r.in(1.7, 2.4)); }, nullptr, {3, 50, 3}, {3, 3, 3}},
    {"a small room, laps 1.2-3 s", [](Random& r, std::vector<Pilot>& p, Rough&) { p.resize(1), p[0].mhz = kRaceband[0], p[0].flight = room(r, 15, r.in(1.2, 3)); },
     [](Timer& t, Random&, const std::vector<Pilot>& p, float (*)(const Pilot&)) {
         t.seat(0, true, p[0].mhz, (float)(p[0].flight.gateDb + 10 - 4) * 64);   // Manual's pass end is 2.5 dB lower
         t.run(p[0].flight.db.size() / 1e3);
     }, {5, -1, -1}, {130, 30, 30}},   // Auto and Tuned need 10 dB between two passes
    {"a small room, uneven laps", [](Random& r, std::vector<Pilot>& p, Rough&) { p.resize(1), p[0].mhz = kRaceband[0], p[0].flight = room(r, 15, r.in(1.2, 3), true); },
     [](Timer& t, Random&, const std::vector<Pilot>& p, float (*)(const Pilot&)) {
         t.seat(0, true, p[0].mhz, (float)(p[0].flight.gateDb + 10 - 6) * 64);
         t.run(p[0].flight.db.size() / 1e3);
     }, {30, -1, -1}, {450, 30, 30}},   // Auto and Tuned need 10 dB between two passes
    // The seat goes to the next pilot 50 to 600 ms after the last one's pass.
    {"next heat straight after", [](Random& r, std::vector<Pilot>& p, Rough&) { p = course(r, 1); },
     [](Timer& t, Random& r, const std::vector<Pilot>& p, float (*level)(const Pilot&)) {
         t.seat(0, true, p[0].mhz, level(p[0]));
         t.run(p[0].flight.gates.back() + r.in(0.3, 0.6));
         t.seat(0, true, 5917, 2300);
         t.run(p[0].flight.db.size() / 1e3);
     }, {10, 150, 150}, {120, 30, 30}},
    {"seat off straight after", [](Random& r, std::vector<Pilot>& p, Rough&) { p = course(r, 1); },
     [](Timer& t, Random& r, const std::vector<Pilot>& p, float (*level)(const Pilot&)) {
         t.seat(0, true, p[0].mhz, level(p[0]));
         t.run(p[0].flight.gates.back() + r.in(0.3, 0.6));
         t.seat(0, false, p[0].mhz, level(p[0]));
         t.run(p[0].flight.db.size() / 1e3 + 20);
     }, {10, 150, 150}, {120, 30, 30}},
    {"threshold moved in passes", [](Random& r, std::vector<Pilot>& p, Rough&) { p = course(r, 1); },
     [](Timer& t, Random& r, const std::vector<Pilot>& p, float (*level)(const Pilot&)) {
         t.seat(0, true, p[0].mhz, level(p[0]));
         for (size_t k = 2; k < p[0].flight.gates.size(); ++k) {
             t.run(p[0].flight.gates[k] + r.in(0.2, 0.7));
             t.seat(0, true, p[0].mhz, level(p[0]) + (k % 2 ? 32 : 0));
         }
         t.run(p[0].flight.db.size() / 1e3);
     }, {15, 20, 10}, {120, 30, 30}},
};

}  // namespace

int main(int argc, char** argv) {
    const int n = argc > 1 ? atoi(argv[1]) : 2;
    const uint64_t first = argc > 2 ? strtoull(argv[2], nullptr, 10) : 1;
    const char* part = argc > 3 ? argv[3] : "";
    const char* const modes[3] = {"manual", "auto", "tuned"};
    printf("%-26s %-7s %7s %7s %7s %7s   off by, ms: half, 99 %%, most\n", "", "", "gates", "lost %", "false %", "twice %");
    for (const Kind& k : kKinds) {
        if (!strstr(k.name, part)) continue;
        for (int m = 0; m < 3; ++m) {
            Sum s;
            for (int i = 0; i < n; ++i) {
                Random r(first + (uint64_t)i);
                std::vector<Pilot> pilots;
                Rough rough;
                k.make(r, pilots, rough);
                // The clock: just started, about to go round in 32 bits, or weeks on.
                const uint64_t from = i % 3 == 0 ? 2000000 : i % 3 == 1 ? 0xFFFFFFFFull - 20000000 : 50ull * 86400 * 1000000 - 15000000;
                Timer t(pilots, (detect::Mode)m, from, first + (uint64_t)i + 77, rough);
                if (m == 2)
                    for (unsigned a = 0; a < pilots.size(); ++a) t.detector->setPeak(a, (uint16_t)std::max(64.0, std::min(4000.0, (pilots[a].flight.gateDb + 10) * 64)));
                size_t longest = 0;
                for (const Pilot& p : pilots) longest = std::max(longest, p.flight.db.size());
                if (k.fly) k.fly(t, r, pilots, levelFor);
                else {
                    for (unsigned a = 0; a < pilots.size(); ++a) t.seat(a, true, pilots[a].mhz, levelFor(pilots[a]));
                    if (m == 2)
                        for (unsigned a = 0; a < pilots.size(); ++a) t.detector->setPeak(a, (uint16_t)std::max(64.0, std::min(4000.0, (pilots[a].flight.gateDb + 10) * 64)));
                    t.run((double)longest / 1e3);
                }
                sane(t.got);
                score(pilots, t.got, s);
                ++s.flights;
            }
            const double g = s.gates ? s.gates : s.flights;
            const double lost = 100.0 * s.missed / g, extra = 100.0 * s.extra / g, twice = 100.0 * s.twice / g;
            printf("%-26s %-7s %7d %7.1f %7.1f %7.1f   %6.0f %6.0f %6.0f\n", m ? "" : k.name, modes[m], s.gates, lost, extra, twice, s.part(.5), s.part(.99), s.part(1));
            if (s.gates && n < kLeast) continue;
            if (k.lost[m] >= 0) CHECK(s.missed * 1000 <= k.lost[m] * s.gates);
            if (k.none[m] >= 0) CHECK((s.extra + s.twice) * 1000 <= k.none[m] * s.gates);
        }
    }
    printf("test_rough_signal: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
