// PC test for the three detection modes (src/detect.h) on the same simulated
// flights (flights.h): passes missed, passes that were none, and lap errors.
// The simulation is a guess at real flying: the numbers compare the modes and
// catch a change for the worse, they do not promise what a real gate gives.
//
// Auto knows nothing. Tuned has had one fly-through past the same gate, as a
// pilot does it. Manual has its threshold 6 dB under the flight's mean pass
// and its end 10 dB below, and once more as it starts out: 10 and 2.5 dB.
// The pits are far from the timer; the cases with a drone carried or flown
// about near it, and those with other signals than the pilots', are shown but
// not judged.
//
//   test_detect_modes [flights per case] [first flight] [part of a case's name]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <functional>
#include <thread>
#include <vector>

#include "detect.h"
#include "flights.h"
#include "scan_core.h"
#include "wide_video.h"

static std::atomic<int> checks{0}, fails{0};   // from every thread
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("  FAIL %s (%s:%d)\n", #c, __FILE__, __LINE__); \
        }                                                           \
    } while (0)

namespace {

using flights::Breaks;
using flights::Flight;
using flights::Options;
using flights::Random;

// The meter: 0 at -10 dB, 64 units per dB (scan_core.h).
double wireOf(double db) { return std::max(0.0, std::min(4092.0, (db + 10) * 64)); }
constexpr double kNoiseDb = -3;

struct Case {
    const char* name;
    // One seat's signal. peakDb: one metre from the timer.
    std::function<Flight(Random&, double peakDb, unsigned seat)> fly;
    double weakestDb = 20;  // peakDb is from here to 42
    unsigned seats = 1;
    double leakDb = 200;    // a neighbouring channel is heard this much weaker
    bool strongNeighbour = false;   // seat 1 is 1.6 W and not counted, the others 25 mW
    bool judged = true;
    const WideVideo* wide = nullptr;   // digital video: its own jitter and leak
    double topDb = 0;       // the reading stops rising so far under the signal at the gate
    double flownDb = 0;     // the fly-through is so much stronger than the passes
    double part = 1;        // of the flights: a long or heavy case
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

Tally score(const std::vector<double>& found, const Flight& f) {
    Tally t;
    std::vector<bool> used(found.size());
    auto take = [&](double gate) {
        int best = -1;
        for (size_t i = 0; i < found.size(); ++i)
            if (!used[i] && fabs(found[i] - gate) < 0.6 && (best < 0 || fabs(found[i] - gate) < fabs(found[best] - gate)))
                best = (int)i;
        if (best >= 0) used[best] = true;
        return best;
    };
    for (double g : f.alone) take(g);
    double last = NAN;
    for (size_t k = 0; k < f.gates.size(); ++k) {
        const int i = take(f.gates[k]);
        ++t.gates;
        if (i < 0) {
            ++t.missed;
            if (!k) ++t.coldMissed;
            last = NAN;
            continue;
        }
        const double off = found[i] - f.gates[k];
        if (!isnan(last)) t.lapErrMs.push_back(fabs(off - last) * 1000);
        last = off;
    }
    for (bool u : used) t.extra += !u;
    return t;
}

constexpr int kSetups = 4;
const char* const kNames[kSetups] = {"auto", "tuned, one fly-through", "manual, 6 dB under", "manual, 10 dB under"};
const detect::Mode kModes[kSetups] = {detect::Mode::Auto, detect::Mode::Tuned, detect::Mode::Manual, detect::Mode::Manual};

// What the scan makes of a signal: noise added, and its filter (scan_core.h).
struct Meter {
    double level = kNoiseDb;
    uint16_t read(double power, Random& r) {
        level += 0.3 * (10 * log10(power + pow(10, kNoiseDb / 10)) + r.gauss() - level);
        return (uint16_t)(lround(wireOf(level) / 4) * 4);
    }
};

// The fly-through: past the same gate, not quite as the passes after it.
double flyThrough(detect::Detector& d, unsigned seat, double gateDb, Random& r, double fromS) {
    Options once;
    once.laps = 0;
    const Flight f = flights::fly(r, once, 1.5, 30);
    const double higher = gateDb - f.gateDb + 1.5 * r.gauss();
    d.calibrate((uint8_t)(1u << seat), detect::Step::Fly, (uint64_t)(fromS * 1e6));
    Meter meter;
    laprf::PassFinder::Pass p;
    for (size_t ms = 0; ms < f.db.size(); ms += 2)
        d.sample(seat, meter.read(pow(10, (f.db[ms] + higher) / 10), r), (uint64_t)(fromS * 1e6) + ms * 1000, 0, &p);
    return fromS + f.db.size() / 1e3;
}

// One flight of every seat through the detector in each mode.
void run(const Case& c, uint64_t seed, Tally (&out)[kSetups]) {
    Random r(seed), noise(seed + 7);
    std::vector<Flight> f;
    size_t end = 0;
    for (unsigned i = 0; i < c.seats; ++i) {
        const double peak = c.strongNeighbour ? (i ? r.in(20, 24) : r.in(44, 48)) : r.in(c.weakestDb, 42);
        f.push_back(c.fly(r, peak, i));
        if (f.back().gates.empty()) f.back().gateDb = peak - 7;   // a pass there would have been so strong
        end = std::max(end, f.back().db.size());
    }
    detect::Detector detector[kSetups];
    for (int m = 0; m < kSetups; ++m) {
        detector[m].begin();
        detector[m].setMode(kModes[m]);
    }
    detector[2].setDrop(10 * 64);
    double startS = 0;
    for (unsigned i = 0; i < c.seats; ++i) {
        // Again if it was not taken, as the page asks for: a weak one can drown.
        for (int tries = 0; tries < 3 && detector[1].view(i).cal != detect::Cal::Done; ++tries)
            startS = flyThrough(detector[1], i, f[i].gateDb - c.topDb + c.flownDb, noise, startS);
    }
    const uint64_t startUs = (uint64_t)(startS * 1e6);
    std::vector<std::vector<double>> found[kSetups];
    for (auto& m : found) m.resize(c.seats);
    std::vector<Meter> meter(c.seats);
    for (size_t ms = 0; ms < end; ms += c.seats == 1 ? 2 : 1) {
        const unsigned i = ms % c.seats;
        double power = 0;
        for (unsigned j = 0; j < c.seats; ++j) {
            if (ms >= f[j].db.size()) continue;
            const int apart = abs((int)i - (int)j);
            if (c.wide) power += pow(10, f[j].db[ms] / 10) * c.wide->read(37 * ((int)i - (int)j), r.uniform());
            else if (apart < 2) power += pow(10, (f[j].db[ms] - (apart ? c.leakDb : 0)) / 10);
        }
        if (c.topDb > 0) power = std::min(power, pow(10, (f[i].gateDb - c.topDb) / 10));
        const uint16_t wire = meter[i].read(power, r);
        for (int m = 0; m < kSetups; ++m) {
            laprf::PassFinder::Pass p;
            const float threshold = (float)wireOf(f[i].gateDb - c.topDb - (m == 2 ? 6 : 10));
            if (!detector[m].sample(i, wire, startUs + ms * 1000, threshold, &p)) continue;
            // As the LapRF core: at least a second apart.
            auto& list = found[m][i];
            const double at = ((double)p.peakUs - (double)startUs) / 1e6;
            if (list.empty() || at - list.back() >= 1) list.push_back(at);
        }
    }
    for (int m = 0; m < kSetups; ++m)
        for (unsigned i = c.strongNeighbour ? 1 : 0; i < c.seats; ++i) {
            Tally t = score(found[m][i], f[i]);
            t.seats = 1;
            t.unsure = detector[m].view(i).state == detect::SeatState::Unsure;
            out[m].add(t);
        }
}

void show(const char* name, Tally (&t)[kSetups]) {
    printf("  %-36s", name);
    for (Tally& m : t) {
        if (m.gates) printf(" | %4.1f %5.1f %3.0f %4.0f %3d%%", m.missedPct(), m.extraPct(), m.lapErr(0.5), m.lapErr(0.95), 100 * m.unsure / m.seats);
        else printf(" | %5d in %3d flights   ", m.extra, m.seats);
    }
    if (t[0].gates) printf(" | %d of %d\n", t[0].coldMissed, t[0].seats);
    else printf(" |\n");
}

// A case of flights with these options.
Case with(const char* name, std::function<void(Random&, Options&)> set) {
    Case c;
    c.name = name;
    c.fly = [set](Random& r, double peakDb, unsigned seat) {
        Options o;
        set(r, o);
        return flights::fly(r, o, 1 + (seat ? r.in(0, 2) : 0), peakDb);
    };
    return c;
}
Case with(const char* name, const Breaks& b) {
    Case c;
    c.name = name;
    c.fly = [b](Random& r, double peakDb, unsigned) { return flights::fly(r, b, peakDb); };
    c.part = 0.5;
    return c;
}
// So much less than 25 mW is no VTX any more.
Case strong(Case c, double weakestDb = 30) {
    c.weakestDb = weakestDb;
    return c;
}
Case flown(Case c, double db) {
    c.flownDb = db;
    return c;
}
Case shown(Case c) {
    c.judged = false;
    return c;
}
Case seats(Case c, unsigned n, double leakDb, bool strongNeighbour = false) {
    c.seats = n;
    c.leakDb = leakDb;
    c.strongNeighbour = strongNeighbour;
    if (n > 2) c.part = 0.2;
    return c;
}
Case read(Case c, const WideVideo* wide, double topDb = 0) {
    c.wide = wide;
    c.topDb = topDb;
    return c;
}
// Two minutes without a pass.
Case noPass(const char* name, std::function<void(Random&, double peakDb, Flight&)> fill) {
    Case c;
    c.name = name;
    c.fly = [fill](Random& r, double peakDb, unsigned) {
        Flight f;
        f.db.assign(1000, -200.f);
        fill(r, peakDb, f);
        return f;
    };
    c.judged = false;
    return c;
}

std::vector<Case> cases() {
    static const WideVideo clean(27), driven(27, 25);
    auto plain = [](Random&, Options&) {};
    auto waits = [](Random& r, Options& o) { o.waitM = r.in(3, 10), o.waitS = r.in(3, 8); };
    Breaks alone5{{5}}, alone5Down{{5}}, down{{5}, 4, -10}, far{{5}, 4, -16}, up{{5}, 4, 10}, alone1{{1, 20}};
    alone5.before = alone5Down.before = alone1.before = 0;
    alone5Down.powerDb = -10;
    Breaks near = {{2, 2}};
    near.nearM = 8, near.farM = 25;
    Case pause = with("a break of 10 min, others fly on", plain);
    pause.fly = [](Random& r, double peakDb, unsigned seat) {
        if (!seat) return flights::fly(r, Breaks{{10}}, peakDb);
        Options o;
        o.laps = 45;
        return flights::fly(r, o, 1, peakDb);
    };
    Case hour = with("a break of 60 min", Breaks{{60}});
    hour.part = 0.25;
    Case bursts = noPass("bursts of 20-400 ms, 11 a minute", [](Random& r, double, Flight& f) {
        f.db.assign(120000, -200.f);
        for (size_t at = 0; (at += (size_t)r.in(1000, 10000)) + 400 < f.db.size();)
            for (size_t n = (size_t)r.in(20, 400); n; --n) f.db[at++] = 15;
    });
    return {
        with("practice alone", plain),
        with("first pass 1.5 s after power on", [](Random&, Options& o) { o.coldS = 1.5; }),
        with("takes off beyond the gate", [](Random&, Options& o) { o.beyondGate = true; }),
        with("waits 3-7 m away first", [](Random& r, Options& o) { o.waitM = r.in(3, 7), o.waitS = r.in(8, 40); }),
        with("lands beside the gate", [](Random&, Options& o) { o.lands = true; }),
        with("low passes, null at the gate", [](Random&, Options& o) { o.nulls = true; }),
        with("first two laps slow", [](Random&, Options& o) { o.slowLaps = 2; }),
        with("all laps slow", [](Random&, Options& o) { o.slowLaps = 20; }),
        with("passes 1.2 m apart", [](Random&, Options& o) { o.asideM = 1.2; }),
        strong(with("power 10 dB down in the flight", [](Random&, Options& o) { o.powerLap = 4, o.powerDb = -10; })),
        with("power 10 dB up in the flight", [](Random&, Options& o) { o.powerLap = 4, o.powerDb = 10; }),
        strong(with("power 16 dB down in the flight", [](Random&, Options& o) { o.powerLap = 3, o.powerDb = -16, o.laps = 12; }), 36),
        with("a break of 1 min", Breaks{{1}}),
        with("a break of 5 min", Breaks{{5}}),
        with("a break of 20 min", Breaks{{20}}),
        hour,
        with("breaks of 5, 20, 1 and 10 min", Breaks{{5, 20, 1, 10}}),
        with("one pass alone, 5 min", alone5),
        with("one pass alone, 1 and 20 min", alone1),
        strong(with("one pass alone, 5 min, 10 dB down", alone5Down)),
        strong(with("5 min, then 10 dB down", down)),
        with("5 min, then 10 dB up", up),
        strong(with("5 min, then 16 dB down", far), 36),
        seats(pause, 3, 38),
        seats(with("eight pilots", waits), 8, 38),
        seats(with("25 mW beside 1.6 W", plain), 2, 36, true),
        // HDZero, on Raceband where there is more than one.
        read(with("HDZero alone", plain), &clean),
        read(with("HDZero, flat top 8 dB down", plain), &clean, 8),
        read(with("analogue, flat top 8 dB down", plain), nullptr, 8),
        read(seats(with("eight HDZero", waits), 8, 0), &clean),
        read(seats(with("eight HDZero, shoulders at -25 dB", waits), 8, 0), &driven),
        read(seats(with("HDZero 25 mW beside 1.6 W", plain), 2, 0, true), &clean),
        with("turns back after the first pass", [](Random&, Options& o) { o.turnsBack = true, o.laps = 12; }),
        // Hard ones, not judged.
        shown(flown(with("fly-through 12 dB too strong", plain), 12)),
        shown(flown(with("fly-through 18 dB too strong", plain), 18)),
        shown(flown(strong(with("fly-through 12 dB too weak", plain), 32), -12)),
        shown(with("waits 1.5-3 m away first", [](Random& r, Options& o) { o.waitM = r.in(1.5, 3), o.waitS = r.in(8, 40); })),
        shown(with("course at twice the distance", [](Random&, Options& o) { o.ratio = 2; })),
        shown(with("carried 8-25 m away in the breaks", near)),
        noPass("carried 30-60 m away", [](Random& r, double p, Flight& f) { flights::carry(r, f, p, 120, 30, 60); }),
        noPass("carried 8-25 m away", [](Random& r, double p, Flight& f) { flights::carry(r, f, p, 120, 8, 25); }),
        noPass("carried 1.5-25 m away", [](Random& r, double p, Flight& f) { flights::carry(r, f, p, 120, 1.5, 25); }),
        noPass("flown about 8-25 m away", [](Random& r, double p, Flight& f) { flights::carry(r, f, p, 120, 8, 25, 8); }),
        bursts,
        noPass("1.6 W beside it, not a pilot here", [](Random& r, double, Flight& f) { f.db = flights::fly(r, Options(), 1, r.in(8, 12)).db; }),
    };
}

void compare(int count, int first, const char* only) {
    const std::vector<Case> all = cases();
    std::vector<std::vector<Tally>> result(all.size(), std::vector<Tally>(kSetups));
    std::atomic<size_t> next{0};
    std::vector<std::thread> threads;
    // On half the cores: a computer that builds beside it stays usable.
    for (unsigned n = std::max(1u, std::thread::hardware_concurrency() / 2); n; --n)
        threads.emplace_back([&] {
            for (size_t c; (c = next++) < all.size();) {
                if (!strstr(all[c].name, only)) continue;
                Tally t[kSetups];
                const int flown = std::max(1, (int)(count * all[c].part));
                for (int k = 0; k < flown; ++k) run(all[c], (uint64_t)(first + k) * 1000 + c, t);
                for (int m = 0; m < kSetups; ++m) result[c][m] = t[m];
            }
        });
    for (auto& t : threads) t.join();
    printf("  missed %%, extra %%, lap error ms (half, 95 %% within), seats shown as unsure; first passes missed (auto)\n  %-36s", "");
    for (const char* name : kNames) printf(" | %-23s", name);
    printf(" |\n");
    Tally sum[kSetups];
    bool judging = true;
    for (size_t c = 0; c < all.size(); ++c) {
        if (!result[c][0].seats) continue;
        if (judging && !all[c].judged) show("all of these", sum);
        judging = all[c].judged;
        Tally t[kSetups];
        for (int m = 0; m < kSetups; ++m) {
            t[m] = result[c][m];
            if (judging) sum[m].add(t[m]);
        }
        show(all[c].name, t);
    }
    if (*only) return;
    // Auto is worth having, and a fly-through its trouble.
    CHECK(sum[0].missedPct() < 5 && sum[0].extraPct() < 6 && sum[0].lapErr(0.5) < 45);
    CHECK(sum[1].missedPct() < 4 && sum[1].extraPct() < 8 && sum[1].lapErr(0.5) < 45);
    CHECK(sum[1].coldMissed < sum[0].coldMissed);
}

// A round whose start signal comes when the drone has stood 3 to 4 m before the
// gate for a while, in Auto: how often the first pass is found. In practice it
// is more seldom (auto_finder.h).
void startSignal(int count) {
    int found[2] = {};
    for (int round = 0; round < 2; ++round)
        for (int seed = 1; seed <= count; ++seed) {
            Random r(seed), noise(seed + 7);
            Options o;
            o.laps = 3, o.waitM = r.in(3, 4), o.waitS = r.in(15, 40);
            const Flight f = flights::fly(r, o, 3, r.in(28, 48));
            const double signal = 3 + o.waitS - r.in(0.2, 1.2);
            detect::Detector d;
            d.begin();
            d.setMode(detect::Mode::Auto);
            Meter meter;
            bool first = false;
            for (size_t ms = 0; ms < f.db.size(); ms += 2) {
                laprf::PassFinder::Pass p;
                d.tick(ms * 1000, !round || (double)ms / 1e3 < signal);
                if (d.sample(0, meter.read(pow(10, f.db[ms] / 10), noise), ms * 1000, 0, &p)) first |= fabs((double)p.peakUs / 1e6 - f.gates[0]) < 1;
            }
            found[round] += first;
        }
    printf("starts 3-4 m before the gate: the first pass is found %d times of %d in a round, %d in practice\n", found[1], count, found[0]);
    CHECK(found[1] * 100 >= count * 70 && found[0] < found[1]);
}

// Walking pace, 1.5 m beside the timer, after a fly-through: a drone that is so
// long at its top is not one that stands there, in a round or out of it.
void slowlyPast(int count) {
    int found[2] = {}, passes = 0;
    for (int round = 0; round < 2; ++round)
        for (int seed = passes = 0; seed < count; ++seed) {
            Random r(seed + 1), noise(seed + 7);
            flights::Fading fade;
            std::vector<double> gates, times;
            detect::Detector d;
            d.begin();
            d.setMode(detect::Mode::Tuned);
            Meter meter;
            uint64_t us = 0;
            const auto past = [&](double speed) {
                gates.push_back(us / 1e6 + 15 / speed);
                for (double x = -15; x < 40; us += 2000) {
                    const double v = x < 15 ? speed : 8, away = flights::distance(x, 1.5);
                    fade.next(r, v, away);
                    const double db = flights::levelAt(42, away) + fade.next(r, v, away);
                    laprf::PassFinder::Pass p;
                    d.tick(us, !round);
                    if (d.sample(0, meter.read(pow(10, db / 10), noise), us, 0, &p)) times.push_back(p.peakUs / 1e6);
                    x += v * 2e-3;
                }
            };
            d.calibrate(1, detect::Step::Fly, 0);
            past(10);
            for (int k = 0; k < 5; ++k) past(1);
            for (size_t k = 1; k < gates.size(); ++k, ++passes)
                for (double t : times)
                    if (fabs(t - gates[k]) < 1) {
                        ++found[round];
                        break;
                    }
        }
    printf("1 m/s, 1.5 m beside, Tuned: %d passes of %d found in a round, %d in practice\n", found[1], passes, found[0]);
    CHECK(found[1] * 100 >= passes * 80 && found[0] * 100 >= passes * 80);
}

// One pilot flies, with so many seats on: it must not matter how many. The scan
// itself, a hop and a dump 0.14 ms as on the timer.
struct FlightRadio : scan::RadioPort {
    const Flight* flight = nullptr;
    int tuned = 0;
    double us = 0;
    Random random{1};
    void hop(int mhz, int) override { tuned = mhz; }
    bool measure(float* db, uint32_t* tUs) override {
        us += 137;
        *tUs = (uint32_t)us;
        const size_t ms = std::min(flight->db.size() - 1, (size_t)(us / 1000));
        const double power = tuned == channels::kMinMhz ? pow(10, flight->db[ms] / 10) : 0;
        *db = (float)std::min(53.75, 10 * log10(power + pow(10, kNoiseDb / 10)) + random.gauss());
        return true;
    }
    bool check() override { return true; }
    int gainMax() override { return 89; }
};

Tally withSeats(unsigned seats, detect::Mode mode, int count) {
    static thread_local detect::Detector* detector;
    static thread_local std::vector<double>* found;
    Tally all;
    for (int k = 0; k < count; ++k) {
        Random r((uint64_t)k + 1);
        const Flight f = flights::fly(r, Options(), 5, r.in(24, 42));
        FlightRadio radio;
        radio.flight = &f;
        scan::Core scanner(radio, scan::kDefaultGain, true);
        uint16_t mhz[scan::kSlots] = {};
        for (unsigned i = 0; i < seats; ++i) mhz[i] = (uint16_t)(channels::kMinMhz + 40 * i);
        scanner.setFrequencies(mhz);
        detect::Detector d;
        d.begin();
        d.setMode(mode);
        if (mode == detect::Mode::Tuned) d.setPeak(0, (uint16_t)wireOf(f.gateDb));
        std::vector<double> passes;
        detector = &d, found = &passes;
        scanner.onSample = [](unsigned seat, uint16_t rssi, uint32_t tUs) {
            laprf::PassFinder::Pass p;
            if (detector->sample(seat, (uint16_t)(rssi * 4), tUs, 4000, &p) && !seat) found->push_back(p.peakUs / 1e6);
        };
        for (; radio.us < f.db.size() * 1e3; radio.us += 10) scanner.cycle((uint32_t)radio.us);
        all.add(score(passes, f));
    }
    return all;
}

void seatsOn(int count) {
    const unsigned seats[4] = {8, 3, 2, 1};
    Tally t[4][2];
    std::vector<std::thread> threads;
    for (int s = 0; s < 4; ++s)
        threads.emplace_back([&t, &seats, s, count] { for (int m = 0; m < 2; ++m) t[s][m] = withSeats(seats[s], kModes[m], count); });
    for (auto& x : threads) x.join();
    for (int s = 0; s < 4; ++s) {
        printf("  %u seats on:", seats[s]);
        for (int m = 0; m < 2; ++m) {
            printf(" %s missed %.1f %%, extra %.1f %%, lap error %.0f ms (95 %% %.0f)%s", m ? "tuned" : "auto", t[s][m].missedPct(), t[s][m].extraPct(),
                   t[s][m].lapErr(.5), t[s][m].lapErr(.95), m ? "\n" : ";");
            CHECK(t[s][m].missedPct() <= t[0][m].missedPct() + 3 && t[s][m].extraPct() <= t[0][m].extraPct() + 3);
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    compare(argc > 1 ? atoi(argv[1]) : 8, argc > 2 ? atoi(argv[2]) : 1, argc > 3 ? argv[3] : "");
    if (argc < 4) startSignal(100), slowlyPast(30);
    if (argc < 4) seatsOn(argc > 1 ? atoi(argv[1]) : 10);
    printf("test_detect_modes: %d checks, %d failures\n", checks.load(), fails.load());
    return fails ? 1 : 0;
}
