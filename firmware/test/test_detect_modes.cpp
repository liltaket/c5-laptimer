// PC test for the three detection modes (src/detect.h) on the same simulated
// flights (flights.h): passes missed, passes that were none, and lap errors.
// The simulation is a guess at real flying: the numbers compare the modes and
// catch a change for the worse, they do not promise what a real gate gives.
//
//   test_detect_modes [flights per case] [first flight]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <functional>
#include <thread>
#include <vector>

#include "detect.h"
#include "flights.h"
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

using flights::Flight;
using flights::Options;
using flights::Random;

// The meter: 0 at -10 dB, 64 units per dB (scan_core.h).
double wireOf(double db) { return std::max(0.0, std::min(4092.0, (db + 10) * 64)); }
constexpr double kNoiseDb = -3;

struct Case {
    const char* name;
    std::function<void(Random&, Options&)> set;
    unsigned seats = 1;
    double leakDb = 200;    // a neighbouring channel is heard this much weaker
    bool strongNeighbour = false;   // seat 1 is 1.6 W and not counted, the others 25 mW
    bool judged = true;     // else shown only: the drone passes the timer outside of the gate too
    const WideVideo* wide = nullptr;   // digital video: its own jitter and leak
    double topDb = 0;       // the reading stops rising so far under the signal at the gate
};

struct Tally {
    int gates = 0, missed = 0, extra = 0, coldMissed = 0, seats = 0, unsure = 0;
    std::vector<double> lapErrMs;
    void add(const Tally& o) {
        gates += o.gates, missed += o.missed, extra += o.extra, coldMissed += o.coldMissed;
        seats += o.seats, unsure += o.unsure;
        lapErrMs.insert(lapErrMs.end(), o.lapErrMs.begin(), o.lapErrMs.end());
    }
    double missedPct() const { return 100.0 * missed / gates; }
    double extraPct() const { return 100.0 * extra / gates; }
    double lapErr(double part) {
        if (lapErrMs.empty()) return 0;
        std::sort(lapErrMs.begin(), lapErrMs.end());
        return lapErrMs[(size_t)(part * (lapErrMs.size() - 1))];
    }
};

Tally score(const std::vector<double>& found, const std::vector<double>& gates) {
    Tally t;
    std::vector<bool> used(found.size());
    double last = NAN;
    for (size_t k = 0; k < gates.size(); ++k) {
        int best = -1;
        for (size_t i = 0; i < found.size(); ++i)
            if (!used[i] && fabs(found[i] - gates[k]) < 0.6 &&
                (best < 0 || fabs(found[i] - gates[k]) < fabs(found[best] - gates[k])))
                best = (int)i;
        ++t.gates;
        if (best < 0) {
            ++t.missed;
            if (!k) ++t.coldMissed;
            last = NAN;
            continue;
        }
        used[best] = true;
        const double off = found[best] - gates[k];
        if (!isnan(last)) t.lapErrMs.push_back(fabs(off - last) * 1000);
        last = off;
    }
    for (bool u : used) t.extra += !u;
    return t;
}

const detect::Mode kModes[] = {detect::Mode::Auto, detect::Mode::Tuned, detect::Mode::Manual};

// One flight of every seat through the detector in each mode.
void run(const Case& c, uint64_t seed, Tally (&out)[3]) {
    Random r(seed);
    std::vector<Flight> f;
    size_t end = 0;
    for (unsigned i = 0; i < c.seats; ++i) {
        Options o;
        c.set(r, o);
        const double peak = c.strongNeighbour ? (i ? r.in(20, 24) : r.in(44, 48)) : r.in(20, 42);
        f.push_back(flights::fly(r, o, 1 + (c.seats > 1 ? r.in(0, 2) : 0), peak));
        end = std::max(end, f.back().db.size());
    }
    detect::Detector detector[3];
    for (int m = 0; m < 3; ++m) {
        detector[m].begin();
        detector[m].setMode(kModes[m]);
    }
    // Tuned and Manual are set as well as can be: from the flight's real passes.
    std::vector<float> threshold(c.seats);
    for (unsigned i = 0; i < c.seats; ++i) {
        detector[1].setPeak(i, (uint16_t)wireOf(f[i].gateDb));
        threshold[i] = (float)wireOf(f[i].gateDb - 10);
    }
    std::vector<std::vector<double>> found[3];
    for (auto& m : found) m.resize(c.seats);
    std::vector<double> filtered(c.seats, kNoiseDb);
    for (size_t ms = 0; ms < end; ms += c.seats == 1 ? 2 : 1) {
        const unsigned i = ms % c.seats;
        double power = pow(10, kNoiseDb / 10);
        for (unsigned j = 0; j < c.seats; ++j) {
            const int apart = abs((int)i - (int)j);
            if (c.wide) {
                if (ms < f[j].db.size())
                    power += pow(10, f[j].db[ms] / 10) * c.wide->read(37 * ((int)i - (int)j), r.uniform());
                continue;
            }
            if (ms < f[j].db.size() && apart < 2) power += pow(10, (f[j].db[ms] - (apart ? c.leakDb : 0)) / 10);
        }
        if (c.topDb > 0) power = std::min(power, pow(10, (f[i].gateDb - c.topDb) / 10));
        filtered[i] += 0.3 * (10 * log10(power) + r.gauss() - filtered[i]);   // scan_core.h's filter
        const uint16_t wire = (uint16_t)(lround(wireOf(filtered[i]) / 4) * 4);
        for (int m = 0; m < 3; ++m) {
            laprf::PassFinder::Pass p;
            if (!detector[m].sample(i, wire, ms * 1000, threshold[i], &p)) continue;
            // As the LapRF core: at least a second apart.
            auto& list = found[m][i];
            if (list.empty() || p.peakUs / 1e6 - list.back() >= 1) list.push_back(p.peakUs / 1e6);
        }
    }
    for (int m = 0; m < 3; ++m)
        for (unsigned i = c.strongNeighbour ? 1 : 0; i < c.seats; ++i) {
            Tally t = score(found[m][i], f[i].gates);
            t.seats = 1;
            t.unsure = detector[m].view(i).state == detect::SeatState::Unsure;
            out[m].add(t);
        }
}

void show(const char* name, Tally (&t)[3]) {
    printf("  %-34s", name);
    for (Tally& m : t)
        printf(" | %4.1f %5.1f %3.0f %4.0f %3d%%", m.missedPct(), m.extraPct(), m.lapErr(0.5), m.lapErr(0.95),
               m.seats ? 100 * m.unsure / m.seats : 0);
    printf(" | %d of %d\n", t[0].coldMissed, t[0].seats);
}

void compare(int count, int first) {
    static const WideVideo clean(27), driven(27, 25);
    const std::vector<Case> cases = {
        {"practice alone", [](Random&, Options&) {}},
        {"first pass 1.5 s after power on", [](Random&, Options& o) { o.coldS = 1.5; }},
        {"takes off beyond the gate", [](Random&, Options& o) { o.beyondGate = true; }},
        {"waits 3-7 m away first", [](Random& r, Options& o) { o.waitM = r.in(3, 7), o.waitS = r.in(8, 40); }},
        {"lands beside the gate", [](Random&, Options& o) { o.lands = true; }},
        {"low passes, null at the gate", [](Random&, Options& o) { o.nulls = true; }},
        {"first two laps slow", [](Random&, Options& o) { o.slowLaps = 2; }},
        {"battery change", [](Random&, Options& o) { o.breakLap = 4, o.breakS = 60; }},
        {"power 10 dB down in the flight", [](Random&, Options& o) { o.powerLap = 4, o.powerDb = -10; }},
        {"power 10 dB up in the flight", [](Random&, Options& o) { o.powerLap = 4, o.powerDb = 10; }},
        {"eight pilots", [](Random& r, Options& o) { o.waitM = r.in(3, 10), o.waitS = r.in(3, 8); }, 8, 38},
        {"25 mW beside 1.6 W", [](Random&, Options&) {}, 2, 36, true},
        {"course at twice the distance", [](Random&, Options& o) { o.ratio = 2; }, 1, 200, false, false},
        // HDZero, on Raceband where there is more than one.
        {"HDZero alone", [](Random&, Options&) {}, 1, 0, false, true, &clean},
        {"HDZero, flat top 8 dB down", [](Random&, Options&) {}, 1, 0, false, true, &clean, 8},
        {"analogue, flat top 8 dB down", [](Random&, Options&) {}, 1, 200, false, true, nullptr, 8},
        {"eight HDZero", [](Random& r, Options& o) { o.waitM = r.in(3, 10), o.waitS = r.in(3, 8); }, 8, 0, false, true, &clean},
        {"eight HDZero, shoulders at -25 dB", [](Random& r, Options& o) { o.waitM = r.in(3, 10), o.waitS = r.in(3, 8); }, 8, 0, false, true, &driven},
        {"HDZero 25 mW beside 1.6 W", [](Random&, Options&) {}, 2, 0, true, true, &clean},
    };
    std::vector<std::vector<Tally>> result(cases.size(), std::vector<Tally>(3));
    std::atomic<size_t> next{0};
    std::vector<std::thread> threads;
    // On half the cores: a computer that builds beside it stays usable.
    for (unsigned n = std::max(1u, std::thread::hardware_concurrency() / 2); n; --n)
        threads.emplace_back([&] {
            for (size_t c; (c = next++) < cases.size();) {
                Tally t[3];
                const int flown = cases[c].seats == 8 ? std::max(1, count / 6) : count;
                for (int k = 0; k < flown; ++k) run(cases[c], (uint64_t)(first + k) * 1000 + c, t);
                for (int m = 0; m < 3; ++m) result[c][m] = t[m];
            }
        });
    for (auto& t : threads) t.join();
    printf("  missed %%, extra %%, lap error ms (half, 95 %% within), seats shown as unsure; first passes missed (auto)\n");
    printf("  %-34s | %-23s | %-23s | %-23s |\n", "", "auto", "tuned, true peak given", "manual, 10 dB under");
    Tally all[3];
    for (size_t c = 0; c < cases.size(); ++c) {
        Tally t[3] = {result[c][0], result[c][1], result[c][2]};
        show(cases[c].name, t);
        if (!cases[c].judged) continue;
        for (int m = 0; m < 3; ++m) all[m].add(t[m]);
    }
    show("all but the last", all);
    // Auto is worth having: it misses little, and adds less than the others.
    CHECK(all[0].missedPct() < 4 && all[0].extraPct() < 8);
    CHECK(all[0].extraPct() < all[1].extraPct() && all[0].extraPct() < all[2].extraPct());
    CHECK(all[0].lapErr(0.5) < 70);
}

}  // namespace

int main(int argc, char** argv) {
    compare(argc > 1 ? atoi(argv[1]) : 12, argc > 2 ? atoi(argv[2]) : 1);
    printf("test_detect_modes: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
