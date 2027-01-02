// PC tests for the pass finder (src/detect.h). The simulated passes run the
// timer's whole chain: a fake radio's readings in dB through the scan core
// (its filter and RSSI map), the LapRF core and the finder, to the passes
// the LapRF core reports. The same traces through the old plain threshold
// (threshold_finder.h) show what the finder changes.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

#include "detect.h"
#include "laprf_usb.h"
#include "race_logic.h"
#include "scan_core.h"
#include "threshold_finder.h"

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

constexpr float kDb = detect::kDb;
const uint16_t kRaceband[8] = {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917};

// The noise floor of the scan, in the meter's dB (scan_core.h: idle about
// 116 RSSI, kDbLo -10, 16 RSSI per dB).
constexpr double kFloorDb = -3;

// A small deterministic random source.
struct Random {
    uint64_t state = 0x9E3779B97F4A7C15ull;
    double uniform() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return (double)(state >> 11) / 9007199254740992.0;
    }
    double gauss() {
        const double u = uniform() + 1e-12, v = uniform();
        return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
    }
};

// One pilot on one seat: a pass of the gate every lapS from firstS, at
// speed m/s, d0 metres from the timer at the closest, the signal peakDb
// there (free space: 20 dB a decade of distance).
struct Pilot {
    double peakDb = 32;   // 35 dB over the floor
    double firstS = 3, lapS = 8, speed = 15, d0 = 1, farM = 60;
    int laps = 10;
    double driftDbPerLap = 0;
    // A low pass under the gate: the antenna's null right at the gate.
    double nullDb = 0, nullS = 0.04;
    // Multipath: a notch this far after the gate.
    double notchDb = 0, notchAfterS = 0, notchS = 0.015;
    // Another part of the course this close to the timer, mid-lap.
    double bumpM = 0;

    double onS = 0;   // the VTX is off before this

    double gate(int k) const { return firstS + k * lapS; }
    double end() const { return gate(laps - 1) + lapS / 2; }
    // The signal alone at t, dB.
    double signal(double t) const {
        if (t < onS) return -200;
        int k = (int)floor((t - firstS) / lapS + 0.5);
        if (k < 0) k = 0;
        if (k >= laps) k = laps - 1;
        const double dt = t - gate(k);
        double d = sqrt(d0 * d0 + speed * dt * speed * dt);
        if (d > farM) d = farM;
        if (bumpM > 0) {
            const double mid = dt - lapS / 2;
            const double db = sqrt(bumpM * bumpM + speed * mid * speed * mid);
            if (db < d) d = db;
        }
        double s = peakDb - 20 * log10(d / d0) + driftDbPerLap * k;
        if (nullDb > 0) s -= nullDb * exp(-(dt / nullS) * (dt / nullS));
        if (notchDb > 0) s -= notchDb * exp(-((dt - notchAfterS) / notchS) * ((dt - notchAfterS) / notchS));
        return s;
    }
};

struct Radio : scan::RadioPort {
    const Pilot* pilots[8] = {};
    int tuned = -1;
    uint64_t clock = 0;
    uint32_t stepUs = 1000;   // one hop and dump
    double noiseDb = 1.0;
    double spikeChance = 0;   // a Wi-Fi burst in one dump
    Random random;
    void hop(int mhz, int) override {
        tuned = -1;
        for (int i = 0; i < 8; ++i)
            if (mhz == kRaceband[i]) tuned = i;
    }
    bool measure(float* db, uint32_t* tUs) override {
        clock += stepUs;
        *tUs = (uint32_t)clock;
        double p = pow(10, kFloorDb / 10);
        if (tuned >= 0 && pilots[tuned]) p += pow(10, pilots[tuned]->signal(clock / 1e6) / 10);
        double v = 10 * log10(p) + noiseDb * random.gauss();
        if (spikeChance > 0 && random.uniform() < spikeChance) v += 25;
        *db = (float)v;
        return true;
    }
    bool check() override { return true; }
    int gainMax() override { return 89; }
};

struct Port : laprf::Port {
    bool write(const uint8_t*, size_t) override { return true; }
    void frequencies(const uint16_t*) override {}
};

struct Store : detect::Store {
    std::vector<uint8_t> blob;
    int legacy = -1;
    bool fail = false;
    unsigned saves = 0;
    bool load(uint8_t* data, size_t size) override {
        if (blob.size() != size) return false;
        memcpy(data, blob.data(), size);
        return true;
    }
    bool save(const uint8_t* data, size_t size) override {
        ++saves;
        if (fail) return false;
        blob.assign(data, data + size);
        return true;
    }
    bool loadLegacyDrop(uint16_t* wire) override {
        if (legacy < 0) return false;
        *wire = (uint16_t)legacy;
        return true;
    }
};

struct Pass {
    unsigned seat;
    uint64_t us;
    uint16_t peak;
};
std::vector<Pass>* passSink = nullptr;

// The timer's chain on the PC.
struct Timer {
    Radio radio;
    Port port;
    Store store;
    detect::Detector detector{&store};
    ThresholdFinder plain;
    laprf::Core core{port};
    scan::Core scanner{radio, scan::kDefaultGain, true};
    std::vector<Pass> passes;

    // usePlain: the old threshold instead of the finder.
    explicit Timer(uint8_t seatMask, float threshold, bool usePlain = false) {
        core.setFinder(usePlain ? (laprf::PassFinder*)&plain : &detector);
        detector.begin();
        detector.setMode(detect::Mode::Tuned);
        core.begin(0);
        uint16_t mhz[8] = {};
        for (int i = 0; i < 8; ++i)
            if (seatMask & (1u << i)) mhz[i] = kRaceband[i];
        scanner.setFrequencies(mhz);
        for (unsigned i = 0; i < 8; ++i) setSeat(i, (seatMask >> i) & 1, threshold);
        scanner.onSample = onSample;
        core.onPass = [](uint8_t slot, uint64_t us, uint16_t peak) { passSink->push_back({slot, us, peak}); };
    }
    void setSeat(unsigned seat, bool on, float threshold) {
        uint8_t frame[128];
        size_t n = laprf::rfSetupFrame((uint8_t)(seat + 1), on, kRaceband[seat], threshold, -1, frame, sizeof frame);
        core.injectFrame(frame, n, radio.clock);
    }
    static Timer* current;
    static void onSample(unsigned slot, uint16_t rssi, uint32_t) {
        current->core.sample((uint8_t)slot, rssi, current->radio.clock);
    }
    void runUntil(double seconds) {
        current = this;
        passSink = &passes;
        while (radio.clock < (uint64_t)(seconds * 1e6)) {
            scanner.cycle((uint32_t)radio.clock);
            detector.tick(radio.clock);
            core.tick(radio.clock);
        }
    }
    std::vector<Pass> seatPasses(unsigned seat) const {
        std::vector<Pass> out;
        for (const auto& p : passes)
            if (p.seat == seat) out.push_back(p);
        return out;
    }
};
Timer* Timer::current = nullptr;

// What a race director sees: laps found, missed and extra, and the worst
// lap time error (a constant delay of the filter cancels out of laps).
struct Score {
    int found = 0, missed = 0, extra = 0;
    double worstLapErrMs = 0;
    double worstTimeSpreadMs = 0;   // spread of (pass - gate) over the passes
};

// fromLap: the gate passes before it were the calibration's.
Score score(const std::vector<Pass>& passes, const Pilot& p, int fromLap = 0) {
    Score s;
    std::vector<double> offsets;
    std::vector<bool> used(passes.size(), false);
    for (int k = fromLap; k < p.laps; ++k) {
        int best = -1;
        for (size_t i = 0; i < passes.size(); ++i) {
            const double off = passes[i].us / 1e6 - p.gate(k);
            if (fabs(off) < 0.5 && !used[i] && (best < 0 || fabs(off) < fabs(passes[best].us / 1e6 - p.gate(k))))
                best = (int)i;
        }
        if (best < 0) {
            ++s.missed;
            offsets.push_back(NAN);
            continue;
        }
        used[best] = true;
        ++s.found;
        offsets.push_back(passes[best].us / 1e6 - p.gate(k));
    }
    for (bool u : used) s.extra += u ? 0 : 1;
    double lo = 1e9, hi = -1e9;
    for (size_t k = 0; k < offsets.size(); ++k) {
        if (isnan(offsets[k])) continue;
        lo = fmin(lo, offsets[k]);
        hi = fmax(hi, offsets[k]);
        if (k && !isnan(offsets[k - 1]))
            s.worstLapErrMs = fmax(s.worstLapErrMs, 1000 * fabs(offsets[k] - offsets[k - 1]));
    }
    if (hi >= lo) s.worstTimeSpreadMs = 1000 * (hi - lo);
    return s;
}

void show(const char* name, const Score& s) {
    printf("  %-34s found %2d missed %d extra %d, worst lap error %5.1f ms\n", name, s.found, s.missed, s.extra,
           s.worstLapErrMs);
}

// The wire level a dB reading of the meter maps to (the scan core's map).
float wireOf(double db) { return 4.0f * scan::Core::rssiFromDb((float)db); }

// ---- the passes ----

// A clean pass, calibrated: every lap, timed to a few ms.
void cleanPasses() {
    Pilot p;
    p.onS = 3.5;
    p.firstS = 5;
    Timer t(1, 3200);
    t.radio.pilots[0] = &p;
    t.runUntil(1);
    t.detector.calibrate(1, detect::Step::Fly, t.radio.clock);
    t.runUntil(3.2);   // the VTX still off
    detect::SeatView v = t.detector.view(0);
    CHECK(v.cal == detect::Cal::Fly && !v.hasCalAt && isnan(v.peak) && fabs(v.floor - wireOf(kFloorDb)) < 2 * kDb);
    t.runUntil(p.end());
    // The first gate pass was the fly-through, and is no lap.
    Score s = score(t.seatPasses(0), p, 1);
    show("clean, calibrated", s);
    CHECK(s.found == p.laps - 1 && s.extra == 0 && t.seatPasses(0).size() == (size_t)p.laps - 1);
    CHECK(s.worstLapErrMs < 8);
    v = t.detector.view(0);
    CHECK(v.cal == detect::Cal::Done && v.hasCalAt && v.state == detect::SeatState::Ok && v.held == 0);
    CHECK(fabs(v.peak - wireOf(p.peakDb)) < 2 * kDb);
    CHECK(fabs(v.enter - (v.peak - detect::kDefaultSens)) < 1);
}

// A minute of noise with Wi-Fi bursts: no pass.
void noiseOnly() {
    Pilot none;
    none.peakDb = -100;
    Timer t(1, 2300);
    t.radio.pilots[0] = &none;
    t.radio.spikeChance = 0.01;
    t.radio.noiseDb = 1.5;
    t.runUntil(60);
    CHECK(t.passes.empty());
    CHECK(fabs(t.detector.view(0).floor - wireOf(kFloorDb)) < 3 * kDb);
}

// The same traces through the finder and the old threshold, set alike
// (start kOldSens under the peak, end 2.5 dB under that).
constexpr float kOldSens = 10 * kDb;
struct Compared {
    Score finder, plain;
};
Compared compare(const Pilot& p, double noiseDb = 1.0) {
    const float threshold = wireOf(p.peakDb) - kOldSens;
    Compared c;
    for (int usePlain = 0; usePlain < 2; ++usePlain) {
        Timer t(1, threshold, usePlain);
        t.radio.pilots[0] = &p;
        t.radio.noiseDb = noiseDb;
        // The finder gets the peak as from a fly-through.
        t.detector.setPeak(0, (uint16_t)wireOf(p.peakDb));
        t.runUntil(p.end());
        (usePlain ? c.plain : c.finder) = score(t.seatPasses(0), p);
    }
    return c;
}

// Multipath: a notch below the pass end right after the gate splits the
// pass in two. The old threshold times the first half (the minimum lap
// drops the second); the finder joins them.
void multipathNotch() {
    Pilot p;
    p.notchDb = 18;
    p.notchAfterS = 0.03;
    Compared c = compare(p);
    show("multipath notch: finder", c.finder);
    show("multipath notch: old threshold", c.plain);
    CHECK(c.finder.found == p.laps && c.finder.extra == 0);
    CHECK(c.finder.worstLapErrMs < 10 && c.finder.worstLapErrMs < c.plain.worstLapErrMs / 2);
}

// A low pass under the gate: the antenna's null at the gate leaves two
// lobes around it. The old threshold times one lobe or the other; the
// finder times the middle.
void lowPassTwoLobes() {
    Pilot p;
    p.nullDb = 20;
    p.nullS = 0.06;
    Compared c = compare(p, 1.5);
    show("low pass, two lobes: finder", c.finder);
    show("low pass, two lobes: old threshold", c.plain);
    CHECK(c.finder.found == p.laps && c.finder.extra == 0);
    CHECK(c.finder.worstLapErrMs < 25 && c.finder.worstLapErrMs < c.plain.worstLapErrMs);
}

// A broad, noisy peak (a slow pass, far from the timer): the single highest
// reading wanders; the centroid of the top 3 dB does not.
void broadNoisyPeak() {
    Pilot p;
    p.speed = 6;
    p.d0 = 3;
    p.peakDb = 22;
    Compared c = compare(p, 2.0);
    show("slow wide pass: finder", c.finder);
    show("slow wide pass: old threshold", c.plain);
    CHECK(c.finder.found == p.laps && c.finder.extra == 0);
    CHECK(c.plain.extra > 0);   // the old 2.5 dB end: noise splits the wide pass
    CHECK(c.finder.worstLapErrMs < 40 && c.finder.worstLapErrMs < c.plain.worstLapErrMs / 2);
}

// A burst as strong as a pass but far shorter is none.
void spikeIsNoPass() {
    Timer t(1, 2300);
    t.detector.setPeak(0, 3000);
    float floor = wireOf(kFloorDb);
    laprf::PassFinder::Pass out;
    detect::Detector& d = t.detector;
    uint64_t us = 1000000;
    bool any = false;
    for (int i = 0; i < 200; ++i, us += 2000) any |= d.sample(0, (uint16_t)floor, us, 2300, &out);
    for (int i = 0; i < 10; ++i, us += 2000) any |= d.sample(0, 2800, us, 2300, &out);   // 20 ms
    for (int i = 0; i < 400; ++i, us += 2000) any |= d.sample(0, (uint16_t)floor, us, 2300, &out);
    CHECK(!any);
    for (int i = 0; i < 50; ++i, us += 2000) any |= d.sample(0, 2800, us, 2300, &out);   // 100 ms
    for (int i = 0; i < 400; ++i, us += 2000) any |= d.sample(0, (uint16_t)floor, us, 2300, &out);
    CHECK(any);
}

// Two VTXs 18 dB apart (25 mW and 1.6 W), linked, each calibrated with one
// fly-through. Both lap cleanly, and a part of the course 8 m from the
// timer never counts on the strong one. A plain threshold low enough for
// the weak one counts it.
void weakAndStrongLinked() {
    Pilot weak, strong;
    weak.peakDb = 20;
    strong.peakDb = 38;
    weak.bumpM = strong.bumpM = 8;   // 18 dB under the peak
    weak.lapS = strong.lapS = 12;     // far from the timer between gate and bump
    weak.laps = strong.laps = 8;
    strong.firstS = weak.firstS = 5;
    strong.onS = weak.onS = 3.5;
    Timer t(3, 3200);
    t.radio.pilots[0] = &weak;
    t.radio.pilots[1] = &strong;
    t.runUntil(1);
    t.detector.calibrate(3, detect::Step::Fly, t.radio.clock);
    t.runUntil(weak.end());
    Score w = score(t.seatPasses(0), weak, 1), s = score(t.seatPasses(1), strong, 1);
    show("linked: weak VTX", w);
    show("linked: strong VTX", s);
    CHECK(w.found == weak.laps - 1 && w.extra == 0);
    CHECK(s.found == strong.laps - 1 && s.extra == 0);

    // The old threshold set for the weak one, on the strong one.
    Timer old(2, wireOf(weak.peakDb) - kOldSens, true);
    old.radio.pilots[1] = &strong;
    old.runUntil(strong.end());
    Score o = score(old.seatPasses(1), strong);
    show("one threshold for both: strong VTX", o);
    CHECK(o.extra > 0);
}

// The VTX fades 0.6 dB a lap (it heats up), 9 dB over the race: the usual
// top follows it, and every lap counts.
void driftFollowed() {
    Pilot p;
    p.laps = 16;
    p.driftDbPerLap = -0.6;
    Timer t(1, 3200);
    t.radio.pilots[0] = &p;
    t.detector.setPeak(0, (uint16_t)wireOf(p.peakDb));
    t.runUntil(p.end());
    Score s = score(t.seatPasses(0), p);
    show("VTX fading 9 dB", s);
    CHECK(s.found == p.laps && s.extra == 0);
    const float peak = t.detector.view(0).peak;
    CHECK(peak < wireOf(p.peakDb) - 4 * kDb && peak > wireOf(p.peakDb) - 10 * kDb);

    // Without adapt the peak stays where it was set.
    Timer fixed(1, 3200);
    fixed.radio.pilots[0] = &p;
    detect::Settings set;
    set.adapt = false;
    CHECK(fixed.detector.setShared(set));
    fixed.detector.setPeak(0, (uint16_t)wireOf(p.peakDb));
    fixed.runUntil(p.end());
    CHECK(fixed.detector.view(0).peak == (float)(uint16_t)wireOf(p.peakDb));
}

// A heat of eight, each seat read every 8 ms (one dump a millisecond),
// VTXs from 25 mW to 1 W, two pilots flying low under the gate and one with
// multipath, after one fly-through each.
void fullHeat() {
    Pilot p[8];
    for (int i = 0; i < 8; ++i) {
        p[i].onS = 3.5;
        p[i].firstS = 5 + 0.37 * i;
        p[i].lapS = 7.5 + 0.4 * i;
        p[i].peakDb = 20 + 2.5 * i;
        p[i].speed = 12 + i;
    }
    p[2].nullDb = p[5].nullDb = 18;
    p[2].nullS = p[5].nullS = 0.05;
    p[6].notchDb = 16;
    p[6].notchAfterS = -0.02;
    Timer t(0xFF, 3200);
    for (int i = 0; i < 8; ++i) t.radio.pilots[i] = &p[i];
    t.runUntil(1);
    t.detector.calibrate(0xFF, detect::Step::Fly, t.radio.clock);
    double end = 0;
    for (const auto& q : p) end = fmax(end, q.end());
    t.runUntil(end);
    double worst = 0;
    int found = 0, missed = 0, extra = 0;
    for (unsigned i = 0; i < 8; ++i) {
        CHECK(t.detector.view(i).cal == detect::Cal::Done && !isnan(t.detector.view(i).peak));
        Score s = score(t.seatPasses(i), p[i], 1);
        found += s.found;
        missed += s.missed;
        extra += s.extra;
        worst = fmax(worst, s.worstLapErrMs);
    }
    printf("  %-34s found %2d missed %d extra %d, worst lap error %5.1f ms\n", "heat of 8, 8 ms a seat", found,
           missed, extra, worst);
    CHECK(missed == 0 && extra == 0 && worst < 40);
}

// Tuned without a fly-through is as Auto: the threshold means nothing, and the
// first pass comes with the second.
void learnsWithoutCalibration() {
    Pilot p;
    for (double under : {2.0, 25.0}) {
        Timer t(1, wireOf(p.peakDb - under));
        t.radio.pilots[0] = &p;
        t.runUntil(p.gate(0) + 2);
        detect::SeatView v = t.detector.view(0);
        CHECK(isnan(v.peak) && isnan(v.enter) && v.cal == detect::Cal::Idle);
        CHECK(v.state == detect::SeatState::Learning && v.held == 1 && t.passes.empty());
        t.runUntil(p.end());
        const Score s = score(t.seatPasses(0), p);
        CHECK(s.found == p.laps && s.extra == 0);
        v = t.detector.view(0);
        CHECK(fabs(v.peak - wireOf(p.peakDb)) < 2 * kDb && fabs(v.enter - (v.peak - detect::kDefaultSens)) < 1);
    }
}

void feed(detect::Detector& d, unsigned seat, float level, double fromS, double toS, float threshold = 2300) {
    laprf::PassFinder::Pass out;
    for (uint64_t us = (uint64_t)(fromS * 1e6); us < (uint64_t)(toS * 1e6); us += 2000)
        d.sample(seat, (uint16_t)level, us, threshold, &out);
}

// Readings of one seat every 2 ms: a level that moves in straight lines
// from point to point (seconds, dB), with noise.
struct Trace {
    std::vector<std::pair<double, double>> points;
    double at(double t) const {
        if (t <= points[0].first) return points[0].second;
        for (size_t i = 1; i < points.size(); ++i)
            if (t < points[i].first) {
                const auto &a = points[i - 1], &b = points[i];
                return a.second + (b.second - a.second) * (t - a.first) / (b.first - a.first);
            }
        return points.back().second;
    }
    // Up from low to the top in 0.4 s and down again.
    void pass(double t, double low, double top) {
        points.push_back({t - 0.4, low});
        points.push_back({t, top});
        points.push_back({t + 0.4, low});
    }
};
// roundS: a round runs from then on.
std::vector<Pass> play(detect::Detector& d, const Trace& trace, double fromS, double toS, unsigned seat = 0, double roundS = 1e9) {
    std::vector<Pass> found;
    Random random;
    laprf::PassFinder::Pass out;
    for (uint64_t us = (uint64_t)(fromS * 1e6); us < (uint64_t)(toS * 1e6); us += 2000) {
        const float level = (float)(wireOf(trace.at(us / 1e6)) + 0.5 * kDb * random.gauss());
        if (d.sample(seat, (uint16_t)level, us, 2300, &out)) found.push_back({seat, out.peakUs, out.peak});
        d.tick(us, us / 1e6 < roundS);
    }
    return found;
}

// A drone that stands near the gate before its first pass, and lands there
// after its last: the passes are timed at the gate. Standing closer than 10 dB
// under its passes, it hides the first one, as none of it rises enough: only in
// a round that counts.
void waitsByTheGate() {
    for (double round : {1e9, 0.0, 50.0}) for (double below : {5.0, 8.0, 13.0}) {
        detect::Detector d;
        d.begin();
        d.setMode(detect::Mode::Tuned);
        CHECK(d.setPeak(0, (uint16_t)wireOf(32)));
        Trace t;
        t.points = {{0, 0}, {1, 0}, {5, 32 - below}, {59.6, 32 - below}, {60, 32}, {60.4, 0}};
        t.pass(75, 0, 32);
        t.points.insert(t.points.end(), {{89.6, 0}, {90, 32}, {90.4, 32 - below}, {110, 32 - below}, {112, 0}});
        const std::vector<Pass> found = play(d, t, 0, 115, 0, round);
        const std::vector<double> gates = below < 10 && round > 60 ? std::vector<double>{75, 90} : std::vector<double>{60, 75, 90};
        CHECK(found.size() == gates.size());
        for (size_t i = 0; i < found.size() && i < gates.size(); ++i) CHECK(fabs(found[i].us / 1e6 - gates[i]) < 0.1);
    }
}

// A round that starts from the ground near the gate, in Auto: its first pass is
// one, though the signal hardly rises to it, also when it stood there long before
// the round. A drone that is turned off there is none, nor is the start the
// fly-through. Without a round there is none either.
void startsByTheGate() {
    for (const double round : {0.0, 35.0, 1e9}) for (const bool off : {false, true}) {
        for (double under : {4.0, 6.0, 8.0}) {
            detect::Detector d;
            d.begin();
            d.setMode(detect::Mode::Auto);
            Trace t;
            t.points = {{0, -3}, {1, -3}, {1.2, 30 - under}, {39.5, 30 - under}, {40, 30}, {off ? 40.001 : 40.6, -3}};
            for (int k = 1; k < 4; ++k) t.pass(40 + 12 * k, -3, 30);
            const std::vector<Pass> found = play(d, t, 0, 80, 0, round);
            const size_t first = off || round > 80 ? 1 : 0;
            CHECK(found.size() == 4 - first);
            for (size_t i = 0; i < found.size() && i + first < 4; ++i) CHECK(fabs(found[i].us / 1e6 - 40 - 12 * (double)(i + first)) < 0.1);
        }
    }
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Tuned);
    Trace t;
    t.points = {{0, -3}, {1, -3}, {1.2, 24}, {39.5, 24}, {40, 24}, {41, -3}};
    t.pass(52, -3, 30);
    play(d, t, 0, 10, 0, 0);
    d.calibrate(1, detect::Step::Fly, 10000000);
    play(d, t, 10, 48, 0, 0);
    CHECK(d.view(0).cal == detect::Cal::Fly);
    play(d, t, 48, 55, 0, 0);
    CHECK(d.view(0).cal == detect::Cal::Done && fabs(d.view(0).peak - wireOf(30)) < 2 * kDb);
}

// The fly-through step takes a drone at the gate and nothing else.
void flyThroughOnly() {
    // A transmitter on beside the timer for 8 s, carried away, is not one, nor
    // is a drone held up there for 3 s; the pass after them is.
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Tuned);
    d.calibrate(1, detect::Step::Fly, 0);
    Trace t;
    t.points = {{0, 0}, {3, 0}, {3.1, 48}, {11, 48}, {11.5, 0}, {14, 0}, {14.1, 45}, {17, 45}, {17.1, 0}};
    t.pass(22, 0, 30);
    CHECK(play(d, t, 0, 20).empty());
    CHECK(d.view(0).cal == detect::Cal::Fly && isnan(d.view(0).peak));
    CHECK(play(d, t, 20, 24).empty());
    detect::SeatView v = d.view(0);
    CHECK(v.cal == detect::Cal::Done && v.hasCalAt && fabs(v.peak - wireOf(30)) < 2 * kDb);

    // Bursts of noise in one reading each, five a second: no fly-through, and
    // the pass still counts.
    detect::Detector burst;
    burst.begin();
    burst.setMode(detect::Mode::Tuned);
    burst.calibrate(1, detect::Step::Fly, 0);
    Trace one;
    one.pass(9, 0, 30);
    laprf::PassFinder::Pass ignored;
    for (uint64_t us = 0; us < 11000000; us += 2000) {
        const float level = (float)wireOf(one.at(us / 1e6)) + (us % 200000 ? 0 : 25 * kDb);
        burst.sample(0, (uint16_t)level, us, 2300, &ignored);
        if (us == 7000000) CHECK(burst.view(0).cal == detect::Cal::Fly && isnan(burst.view(0).peak));
    }
    CHECK(burst.view(0).cal == detect::Cal::Done && fabs(burst.view(0).peak - wireOf(30)) < kDb);

    // On beside the timer all along: that ends in a timeout.
    detect::Detector on;
    on.begin();
    on.setMode(detect::Mode::Tuned);
    on.calibrate(1, detect::Step::Fly, 0);
    Trace beside;
    beside.points = {{0, 0}, {2.05, 0}, {2.1, 48}};
    play(on, beside, 0, 100);
    CHECK(on.view(0).cal == detect::Cal::Fly);   // time to power up, arm and take off
    play(on, beside, 100, detect::kFlyCalUs / 1e6 + 1);
    CHECK(on.view(0).cal == detect::Cal::Failed && isnan(on.view(0).peak));

    // Seat 1's drone leaks into seat 2, 38 dB down: seat 2 waits for its own.
    detect::Detector two;
    two.begin();
    two.setMode(detect::Mode::Tuned);
    two.calibrate(3, detect::Step::Fly, 0);
    Trace own, leak;
    own.pass(10, 0, 55);
    leak.pass(10, 0, 17);
    leak.pass(20, 0, 30);
    laprf::PassFinder::Pass out;
    for (uint64_t us = 0; us < 22000000; us += 2000) {
        two.sample(0, (uint16_t)wireOf(own.at(us / 1e6)), us, 2300, &out);
        two.sample(1, (uint16_t)wireOf(leak.at(us / 1e6)), us + 1000, 2300, &out);
        if (us == 15000000)
            CHECK(two.view(0).cal == detect::Cal::Done && two.view(1).cal == detect::Cal::Fly && isnan(two.view(1).peak));
    }
    CHECK(two.view(1).cal == detect::Cal::Done && fabs(two.view(1).peak - wireOf(30)) < kDb);
}

// ---- settings, calibration and the store, on the finder alone ----

void startPoints() {
    detect::Detector d;
    d.begin();
    // Manual: LiveTime's threshold, and nothing moves it.
    feed(d, 0, 500, 0, 1);
    detect::SeatView v = d.view(0);
    CHECK(d.enter(0, 2300) == 2300 && d.enter(0, 300) == 300);
    CHECK(v.enter == 2300 && v.exit == 2300 - detect::kDefaultDrop && v.atThreshold);
    // Auto: no level at all before it has learned, and never an end.
    d.setMode(detect::Mode::Auto);
    CHECK(d.setPeak(0, 3000));   // only for Tuned
    feed(d, 0, 500, 1, 2);
    CHECK(d.enter(0, 2300) == detect::kNoLevel && isnan(d.view(0).enter) && !d.view(0).atThreshold);
    // Tuned: sens under the known top, whatever the threshold.
    d.setMode(detect::Mode::Tuned);
    feed(d, 0, 500, 2, 3);
    v = d.view(0);
    CHECK(d.enter(0, 2300) == 3000 - detect::kDefaultSens && d.enter(0, 100) == d.enter(0, 2300));
    CHECK(v.enter == 3000 - detect::kDefaultSens && isnan(v.exit) && v.peak == 3000 && !v.atThreshold);
    detect::Settings wide;
    wide.sens = 1000;
    CHECK(d.setShared(wide));
    feed(d, 0, 500, 3, 4);
    CHECK(d.view(0).enter == 2000);
    CHECK(d.setPeak(0, 0) && isnan(d.view(0).peak));   // forgotten
    // Out of range: refused, unchanged.
    detect::Settings bad;
    bad.sens = detect::kMaxSens + 1;
    CHECK(!d.setShared(bad) && d.shared().sens == 1000);
    CHECK(!d.setDrop(detect::kMinDrop - 1) && !d.setDrop(detect::kMaxDrop + 1) && d.common().drop == detect::kDefaultDrop);
    CHECK(!d.setOwnSettings(1, bad) && !d.setOwnSettings(8, detect::Settings{}) && !d.setOwn(8, true));
    CHECK(!d.setPeak(8, 3000) && !d.setPeak(0, 5000));
}

void linkedAndOwn() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Tuned);
    CHECK(d.linked());
    detect::Settings shared;
    shared.adapt = false;
    CHECK(d.setShared(shared));
    // Own: a copy of the shared set to start from, and no longer linked.
    CHECK(d.setOwn(2, true));
    CHECK(!d.linked() && d.view(2).own && !d.view(2).set.adapt && d.view(2).set.sens == detect::kDefaultSens);
    detect::Settings own = d.view(2).set;
    own.sens = 1024;   // 16 dB: a pilot who flies high
    CHECK(d.setOwnSettings(2, own));
    CHECK(d.settings(2).sens == 1024 && d.settings(1).sens == detect::kDefaultSens);
    CHECK(d.setPeak(2, 3200) && d.setPeak(1, 3200));
    feed(d, 1, 500, 0, 0.1);
    feed(d, 2, 500, 0, 0.1);
    CHECK(d.enter(2, 0) == 3200 - 1024 && d.enter(1, 0) == 3200 - detect::kDefaultSens);
    // The shared set no longer reaches it.
    shared.sens = 800;
    CHECK(d.setShared(shared) && d.settings(2).sens == 1024 && d.settings(1).sens == 800);
    // Own again later: still its own values.
    CHECK(d.setOwn(2, false) && d.settings(2).sens == 800 && d.view(2).set.sens == 1024);
    CHECK(d.setOwn(2, true) && d.settings(2).sens == 800);   // a fresh copy of the shared set
    CHECK(d.setOwnSettings(2, own) && d.settings(2).sens == 1024);
    // Linking ends every own set.
    d.setLinked(true);
    CHECK(d.linked() && !d.view(2).own && d.settings(2).sens == 800);
}

void calibration() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Tuned);
    d.calibrate(0x03, detect::Step::Fly, 1000000);
    CHECK(d.view(0).cal == detect::Cal::Fly && d.view(1).cal == detect::Cal::Fly && d.view(2).cal == detect::Cal::Idle);
    // Cancel goes back to what the seat had.
    d.calibrate(0x02, detect::Step::Cancel, 4000000);
    CHECK(d.view(1).cal == detect::Cal::Idle);
    CHECK(d.setPeak(1, 3000) && d.view(1).cal == detect::Cal::Done);
    d.calibrate(0x02, detect::Step::Fly, 5000000);
    d.calibrate(0x02, detect::Step::Cancel, 6000000);
    CHECK(d.view(1).cal == detect::Cal::Done);
    // Set by hand, a seat waits for no fly-through.
    CHECK(d.setPeak(0, 3100) && d.view(0).cal == detect::Cal::Done);
    // None came.
    d.calibrate(0x10, detect::Step::Fly, 80000000);
    d.tick(80000000 + detect::kFlyCalUs);
    CHECK(d.view(4).cal == detect::Cal::Fly);
    d.tick(80000000 + detect::kFlyCalUs + 1);
    CHECK(d.view(4).cal == detect::Cal::Failed && !strcmp(detect::calName(d.view(4).cal), "failed"));
    d.calibrate(0x10, detect::Step::Cancel, 300000000);
    CHECK(d.view(4).cal == detect::Cal::Idle);

    // The noise floor creeps up slowly, and falls back quickly.
    feed(d, 0, 470, 0, 2);
    CHECK(d.view(0).floor == 470);
    feed(d, 0, 470 + 20 * kDb, 2, 6);
    CHECK(fabs(d.view(0).floor - (470 + 4e6 / detect::kFloorRiseUs)) < 1);
    feed(d, 0, 470, 6, 8);
    CHECK(d.view(0).floor < 472);
}

void retuneForgets() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Tuned);
    CHECK(d.setPeak(0, 3000) && d.view(0).cal == detect::Cal::Done);
    feed(d, 0, 470, 0, 2.1);
    CHECK(d.view(0).peak == 3000);
    d.retuned(0);
    detect::SeatView v = d.view(0);
    CHECK(v.cal == detect::Cal::Idle && isnan(v.peak) && isnan(v.floor) && isnan(v.enter));
    feed(d, 0, 470, 3, 4);
    CHECK(d.view(0).state == detect::SeatState::Learning);   // as Auto from now on
}

// The readings stop at the top of a pass, for as long as 32 bits of
// microseconds take to turn over: all is as after any other long silence.
void silentForATurn() {
    constexpr double kTurnS = 4294.967296;
    for (detect::Mode mode : {detect::Mode::Manual, detect::Mode::Auto, detect::Mode::Tuned}) {
        std::vector<double> after[2];
        for (int turn = 0; turn < 2; ++turn) {
            detect::Detector d;
            d.begin();
            d.setMode(mode);
            const double onS = 26.01 + (turn ? kTurnS + 0.1 : 3600);
            Trace trace;
            for (double t : {8.0, 14.0, 20.0, 26.0}) trace.pass(t, 6, 40);
            play(d, trace, 0, 26.01);
            Trace later;
            for (double t : {8.0, 14.0, 20.0}) later.pass(onS + t, 6, 40);
            for (const Pass& p : play(d, later, onS, onS + 26)) after[turn].push_back(p.us / 1e6 - onS);
        }
        CHECK(after[0].size() >= 3 && after[0].size() == after[1].size());
        for (size_t i = 0; i < after[0].size() && i < after[1].size(); ++i)
            CHECK(after[0][i] < 0 || fabs(after[0][i] - after[1][i]) < 0.02);   // else from before the silence
    }
}

// The readings stop somewhere on a pass's way down, for a few seconds or for
// long: how long says nothing about the pass.
void silentOnTheWayDown() {
    unsigned told = 0;
    for (double stopS = 14.002; stopS < 14.4; stopS += 0.002) {
        unsigned found[2] = {};
        for (int longer = 0; longer < 2; ++longer) {
            detect::Detector d;
            d.begin();
            d.setMode(detect::Mode::Tuned);
            d.setPeak(0, wireOf(40));
            Trace trace;
            for (double t : {8.0, 14.0}) trace.pass(t, 6, 40);
            for (const Pass& p : play(d, trace, 0, stopS)) found[longer] += p.us > 12000000;
            const double onS = stopS + (longer ? 40 : 9);
            for (const Pass& p : play(d, trace, onS, onS + 2)) found[longer] += p.us > 12000000;
        }
        CHECK(found[0] == found[1]);
        told += found[1];
    }
    CHECK(told > 50);
}

// A guest's channel makes the timer forget a fly-through, but not the owner's.
void guestLeavesNothing() {
    Store store;
    detect::Detector d(&store);
    d.begin();
    d.setMode(detect::Mode::Tuned);
    CHECK(d.setPeak(0, 2900) && d.setPeak(1, 2500) && d.setDrop(300));
    d.tick(0);
    detect::Settings own;
    own.sens = 900;
    CHECK(d.setOwn(5, true) && d.setOwnSettings(5, own));   // not saved yet when the guest comes
    d.guest(true);
    d.retuned(0);
    CHECK(d.view(0).cal == detect::Cal::Idle);
    CHECK(d.setDrop(700) && d.setPeak(3, 1111) && d.setOwn(5, false));
    d.guest(true);   // the same once more
    d.tick(1000000);
    {
        // A restart now: the owner's, with what waited.
        detect::Detector again(&store);
        again.begin();
        CHECK(again.common().drop == 300 && again.view(0).cal == detect::Cal::Done);
        CHECK(again.view(5).own && again.view(5).set.sens == 900 && again.view(3).cal == detect::Cal::Idle);
    }
    d.setMode(detect::Mode::Manual);
    d.tick(2000000);
    d.guest(false);
    feed(d, 0, 480, 0, 0.1);
    feed(d, 1, 480, 0, 0.1);
    CHECK(d.mode() == detect::Mode::Tuned && d.common().drop == 300 && !d.linked());
    CHECK(d.view(0).cal == detect::Cal::Done && d.view(0).peak == 2900 && d.view(1).peak == 2500);
    CHECK(d.view(3).cal == detect::Cal::Idle && d.view(5).own && d.view(5).set.sens == 900);
    d.tick(3000000);
    d.setPeak(0, 3000);   // from now on saved again
    d.tick(4000000);
    detect::Detector again(&store);
    again.begin();
    feed(again, 0, 480, 0, 0.1);
    CHECK(again.mode() == detect::Mode::Tuned && again.view(0).peak == 3000 && again.view(3).cal == detect::Cal::Idle);

    // What could not be saved before the guest came is tried again meanwhile.
    store.fail = true;
    d.setPeak(0, 2800);
    d.tick(5000000);
    d.guest(true);
    d.retuned(0);
    store.fail = false;
    d.tick(5000000 + detect::kSaveRetryUs);
    again.begin();
    feed(again, 0, 480, 0, 0.1);
    CHECK(again.view(0).peak == 2800);
}

// The guest changes one seat: the others go on as they are, with a pass that
// waits for its time.
void guestLeavesOthersAlone() {
    detect::Detector plain, d;
    size_t found = 0;
    plain.begin();
    d.begin();
    for (uint64_t us = 0; us < 60000000; us += 1000) {
        const double s = fmod(us / 1e6, 10) - 5;
        const uint16_t wire = (uint16_t)((int)(400 + 2600 * exp(-s * s / 0.1)) & ~3);
        if (us == 25100000) d.guest(true);
        if (us == 26000000) d.retuned(3);
        if (us == 45100000) d.guest(false);
        laprf::PassFinder::Pass a = {}, b = {};
        const bool was = plain.sample(0, wire, us, 2300, &a), is = d.sample(0, wire, us, 2300, &b);
        CHECK(was == is && a.peakUs == b.peakUs && a.peak == b.peak);
        found += is;
    }
    CHECK(found == 6);
}

void storeRoundTrip() {
    Store store;
    store.legacy = 640;   // a pass end saved by an older firmware
    {
        detect::Detector d(&store);
        d.begin();
        CHECK(d.common().drop == 640 && d.mode() == detect::Mode::Manual);
        d.setMode(detect::Mode::Tuned);
        d.tick(0);
        CHECK(store.blob.size() == detect::kStoredSize);
        detect::Settings own;
        own.sens = 900;
        own.adapt = false;
        CHECK(d.setOwn(5, true) && d.setOwnSettings(5, own));
        CHECK(d.setPeak(5, 2900));
        d.tick(3000000);
    }
    store.legacy = 200;   // ignored now that the new store has settings
    detect::Detector d(&store);
    d.begin();
    feed(d, 5, 480, 0, 0.1);
    detect::SeatView v = d.view(5);
    CHECK(!d.linked() && d.common().drop == 640 && v.own && v.set.sens == 900 && !v.set.adapt);
    CHECK(d.mode() == detect::Mode::Tuned);
    CHECK(v.peak == 2900 && v.enter == 2000 && v.cal == detect::Cal::Done && !v.hasCalAt);
    CHECK(d.view(0).cal == detect::Cal::Idle && isnan(d.view(0).peak));

    // A damaged store: the defaults.
    store.blob[10] ^= 1;
    store.legacy = -1;
    d.begin();
    CHECK(d.linked() && d.common().drop == detect::kDefaultDrop && !d.view(5).own && d.mode() == detect::Mode::Manual);

    // No save while a race runs; it is made up for afterwards.
    const unsigned held = store.saves;
    store.fail = false;
    CHECK(d.setPeak(0, 2800));
    d.tick(50000000, false);
    CHECK(store.saves == held);
    d.tick(50001000, true);
    CHECK(store.saves == held + 1);

    // A refused save is tried again later, not every step.
    store.fail = true;
    CHECK(d.setPeak(1, 3000));
    const unsigned before = store.saves;
    d.tick(100000000);
    d.tick(100001000);
    CHECK(store.saves == before + 1 && d.saveFailures() == 1);
    store.fail = false;
    d.tick(100000000 + detect::kSaveRetryUs);
    CHECK(store.saves == before + 2 && store.blob.size() == detect::kStoredSize);
}

// A drone that hovers at the gate for some seconds is a pass. As the first one
// it is only when it comes as close as the fly-through did, not 4 dB under it.
void longPass() {
    struct Case { bool first; double top; size_t passes; };
    for (const Case& c : {Case{true, 32, 1}, Case{true, 28, 0}, Case{false, 32, 3}, Case{false, 28, 3}}) {
        detect::Detector d;
        d.begin();
        d.setMode(detect::Mode::Tuned);
        CHECK(d.setPeak(0, (uint16_t)wireOf(32)));
        Trace t;
        t.points = {{0, 0}};
        if (!c.first) t.pass(10, 0, 32), t.pass(20, 0, 32);
        t.points.insert(t.points.end(), {{29.9, 0}, {30, c.top}, {34.5, c.top}, {34.6, 0}});
        const std::vector<Pass> found = play(d, t, 0, 40);
        CHECK(found.size() == c.passes);
        if (found.size() == c.passes && c.passes)
            CHECK(found.back().us > 29900000 && found.back().us < 34600000);
    }
}

// ---- the other modes ----

// Manual finds the passes of the plain threshold this timer had before
// (threshold_finder.h), but for more of them while it waits for the top, and
// those with a stronger one near them.
void manualIsPlain() {
    Random random;
    detect::Detector d;
    d.begin();
    CHECK(d.mode() == detect::Mode::Manual && d.linked());
    ThresholdFinder plain;
    CHECK(detect::kDefaultDrop == ThresholdFinder::kDrop);
    double level = 500;
    std::vector<laprf::PassFinder::Pass> found, all;
    for (uint64_t us = 0; us < 600000000; us += 1000) {
        level += 60 * random.gauss() + (random.uniform() < 0.002 ? 1500 * (random.uniform() - 0.5) : 0);
        level = fmax(0, fmin(4092, level));
        if (random.uniform() < 0.00002) {
            const bool armed = random.uniform() < 0.5;
            d.stop(0, armed);
            plain.stop(0, armed);
        }
        const float threshold = 1500 + 500 * (us / 60000000 % 3);
        const uint16_t wire = (uint16_t)((int)level & ~3);
        laprf::PassFinder::Pass a = {}, b = {};
        if (plain.sample(0, wire, us, threshold, &b)) all.push_back(b);
        if (d.sample(0, wire, us, threshold, &a)) {
            found.push_back(a);
            CHECK(a.peakUs <= us);
        }
    }
    const auto near = [](const laprf::PassFinder::Pass& a, const laprf::PassFinder::Pass& b, uint64_t us) {
        return (a.peakUs > b.peakUs ? a.peakUs - b.peakUs : b.peakUs - a.peakUs) < us;
    };
    int others = 0, lost = 0;
    for (const auto& f : found) others += std::none_of(all.begin(), all.end(), [&](const auto& p) { return near(p, f, detect::kWaitUs); });
    for (const auto& p : all) {
        if (p.peakUs > 590000000) break;
        lost += std::none_of(found.begin(), found.end(), [&](const auto& f) {
            return near(p, f, detect::kWaitUs) || (f.peak >= p.peak && near(p, f, detect::PassJudge::kHoldUs + detect::kWaitUs));
        });
    }
    CHECK(found.size() > 250 && !others && !lost);
    CHECK(d.setDrop(400));
    CHECK(d.view(0).enter == d.view(0).exit + 400 && d.view(0).atThreshold);
}

// Manual's threshold is crossed on the way to the top, and fades end the pass
// there: one pass, at the top, soon after it. The threshold makes no difference
// to its time, nor does a fade in the top.
void manualTimesTheTop() {
    for (double under : {3, 6, 12, 20})
        for (double fade : {0, 1}) {
            detect::Detector d;
            d.begin();
            Trace t;
            t.points = {{0, -3}, {4.6, -3}, {4.78, 14}, {4.8, 6}, {4.82, 16}, {4.98, 30}};
            if (fade) t.points.push_back({5, 22});
            t.points.insert(t.points.end(), {{5.02, 30}, {5.18, 16}, {5.2, 6}, {5.22, 14}, {5.4, -3}});
            laprf::PassFinder::Pass p;
            std::vector<double> at;
            bool held = false;
            for (uint64_t us = 0; us < 8000000; us += 1000) {
                if (d.sample(0, (uint16_t)wireOf(t.at(us / 1e6)), us, (float)wireOf(30 - under), &p)) {
                    at.push_back(p.peakUs / 1e6);
                    CHECK(us > 5000000 && us < 5000000 + detect::kAfterTopUs + 50000);
                    CHECK(p.peak >= wireOf(29.5) && d.holding(0, us) == 0);
                }
                held |= d.holding(0, us) == 1;
                CHECK(d.holding(6000000, us) == 0);
            }
            CHECK(at.size() == 1 && held);
            if (at.size() == 1) CHECK(fabs(at[0] - 5) < 0.01);
        }
}

// It does not wait for ever for a top that keeps climbing, nor hand over a pass
// from before its seat was turned off.
void manualWaits() {
    Trace t;
    t.points = {{0, -3}, {5, -3}, {5.1, 14}, {5.12, 8}, {5.14, 14}, {15, 30}, {20, -3}};
    detect::Detector d;
    d.begin();
    laprf::PassFinder::Pass p;
    uint64_t first = 0;
    for (uint64_t us = 0; us < 10000000 && !first; us += 1000)
        if (d.sample(0, (uint16_t)wireOf(t.at(us / 1e6)), us, (float)wireOf(12), &p)) first = us;
    CHECK(first > 5100000 && first <= 5100000 + detect::kWaitUs + 1000);

    for (bool off : {false, true}) {
        detect::Detector e;
        e.begin();
        int passes = 0;
        for (uint64_t us = 0; us < 12000000; us += 1000) {
            if (us == 5130000) e.stop(0, true);
            if (off && us >= 5130000 && us < 8500000) continue;
            passes += e.sample(0, (uint16_t)wireOf(us < 5130000 ? t.at(us / 1e6) : -3), us, (float)wireOf(12), &p);
        }
        CHECK(passes == (off ? 0 : 1));
    }
}

// A pass that has ended, and only waits for the rest of its top, when its seat
// is turned off or given another channel: it was flown there.
void seatGivenAway() {
    Pilot p;
    p.laps = 2;
    for (int off = 0; off < 2; ++off) {
        Timer t(1, 2000);
        t.detector.setMode(detect::Mode::Manual);
        t.radio.pilots[0] = &p;
        for (int k = 0; k < 40 && !t.detector.holding(0, t.radio.clock); ++k) t.runUntil(p.gate(1) + 0.05 + k * 0.01);
        CHECK(t.passes.size() == 1 && t.detector.holding(0, t.radio.clock) == 1);
        uint8_t frame[128];
        const size_t n = laprf::rfSetupFrame(1, !off, off ? kRaceband[0] : 5800, 2000, -1, frame, sizeof frame);
        t.core.injectFrame(frame, n, t.radio.clock);
        CHECK(t.passes.size() == 2);
        CHECK(!t.detector.holding(0, t.radio.clock));
        t.runUntil(p.end() + 5);
        t.setSeat(0, true, 2000);
        t.runUntil(p.end() + 10);
        CHECK(t.passes.size() == 2);
        if (t.passes.size() == 2) CHECK(fabs(t.passes[1].us / 1e6 - p.gate(1)) < 0.02);
    }
}

// Auto and Tuned have no use for the threshold: one that is moved while a drone
// goes by loses it no pass. In Manual a new one may not start a pass by itself.
void thresholdMoved() {
    for (int m = 0; m < 3; ++m) {
        Pilot p;
        p.laps = 6;
        Timer t(1, 2000);
        t.detector.setMode((detect::Mode)m);
        t.detector.setPeak(0, (uint16_t)wireOf(p.peakDb));
        t.radio.pilots[0] = &p;
        for (int k = 0; k < p.laps; ++k) {
            t.runUntil(p.gate(k) + (m ? 0.05 : 3));
            t.setSeat(0, true, 1990 - 10 * k);
        }
        t.runUntil(p.end());
        CHECK((int)t.passes.size() == p.laps);
    }
    Pilot stands;
    stands.speed = 0;
    Timer t(1, 3500);
    t.detector.setMode(detect::Mode::Manual);
    t.radio.pilots[0] = &stands;
    t.runUntil(2);
    t.setSeat(0, true, 1500);
    t.runUntil(4);
    stands.peakDb = -100;
    t.runUntil(8);
    CHECK(t.passes.empty());
}

// A seat in Manual with a signal that goes straight from one level to another.
struct Ramp {
    detect::Detector d;
    std::vector<laprf::PassFinder::Pass> got;
    uint64_t us = 0;
    Ramp() { d.begin(); }
    void operator()(double from, double to, double ms) {
        laprf::PassFinder::Pass p;
        for (double t = 0; t < ms; ++t, us += 1000)
            if (d.sample(0, (uint16_t)(from + (to - from) * t / ms), us, 2300, &p)) got.push_back(p);
    }
};

// A pass in which the signal rose too little for a hump has its own time: not
// 0 when there was no hump yet, nor that of the last hump on another channel.
void noOldTop() {
    Ramp run;
    auto& got = run.got;
    // On from the start, near: over the noise by less than a hump.
    run(2000, 2000, 1000), run(2000, 2500, 100), run(2500, 2000, 100), run(2000, 2000, 3000);
    CHECK(got.size() == 1 && got[0].peakUs > 1050000 && got[0].peakUs < 1150000);
    // A real one, then another channel where one stands, and a small one there 1.6 s after its top.
    run(2000, 1000, 500), run(1000, 3400, 150), run(3400, 2000, 200), run(2000, 2000, 500);
    run.d.retuned(0);
    run(2000, 2000, 800), run(2000, 2500, 100);
    const uint64_t small = run.us;
    run(2500, 2000, 100), run(2000, 2000, 3000);
    CHECK(got.size() == 3);
    if (got.size() == 3) CHECK(llabs((long long)(got[2].peakUs - small)) < 30000);
}

// Auto, whatever the threshold says: the first pass is held back until the
// second, then both come with their own times, and the rest at once.
void autoFromCold() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Auto);
    CHECK(d.view(0).state == detect::SeatState::Off);
    Trace t;
    t.points = {{0, -3}};
    for (int k = 0; k < 6; ++k) {
        t.pass(5 + 10 * k, -3, 25);
        t.pass(10 + 10 * k, -3, 12);   // elsewhere on the course
    }
    std::vector<Pass> found = play(d, t, 0, 14);
    CHECK(found.empty() && d.view(0).state == detect::SeatState::Learning && d.view(0).held == 2);
    CHECK(isnan(d.view(0).enter) && isnan(d.view(0).exit) && isnan(d.view(0).peak));
    found = play(d, t, 14, 16.5);
    CHECK(found.size() == 2 && d.view(0).state == detect::SeatState::Ok && d.view(0).held == 0);
    CHECK(d.view(0).enter > wireOf(14) && d.view(0).enter < wireOf(20) && isnan(d.view(0).exit));
    CHECK(fabs(d.view(0).peak - wireOf(25)) < 2 * kDb);
    const std::vector<Pass> rest = play(d, t, 16.5, 60);
    found.insert(found.end(), rest.begin(), rest.end());
    CHECK(found.size() == 6);
    for (size_t k = 0; k < found.size(); ++k) CHECK(fabs(found[k].us / 1e6 - (5 + 10 * k)) < 0.03);

    // Another channel, or the mode chosen anew: from cold.
    d.retuned(0);
    CHECK(d.view(0).state == detect::SeatState::Off);
    d.setMode(detect::Mode::Manual);
    d.setMode(detect::Mode::Auto);
    CHECK(play(d, t, 0, 14).empty() && d.view(0).held == 2);
}

// The VTX set 15 dB down: learned again, and the passes held back until then
// all come. Humps that agree on nothing show as unsure.
void autoLearnsAgain() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Auto);
    Trace t;
    t.points = {{0, -3}};
    for (int k = 0; k < 14; ++k) t.pass(5 + 8 * k, -3, k < 5 ? 35 : 20);
    std::vector<Pass> found = play(d, t, 0, 42);
    CHECK(found.size() == 5 && d.view(0).state == detect::SeatState::Ok);
    found = play(d, t, 42, 56);
    CHECK(found.empty());
    found = play(d, t, 56, 113);
    CHECK(found.size() == 9 && fabs(found[0].us / 1e6 - 45) < 0.03 && d.view(0).state == detect::SeatState::Ok);

    detect::Detector lost;
    lost.begin();
    lost.setMode(detect::Mode::Auto);
    Trace odd;
    odd.points = {{0, -3}};
    for (int k = 0; k < 3; ++k) odd.pass(5 + 8 * k, -3, 35);
    odd.pass(40, -3, 24);
    odd.pass(50, -3, 10);
    CHECK(play(lost, odd, 0, 45).size() == 3 && lost.view(0).state == detect::SeatState::Ok && lost.view(0).held == 1);
    CHECK(play(lost, odd, 45, 55).empty() && lost.view(0).state == detect::SeatState::Unsure && lost.view(0).held == 2);
}

// The first two passes 3 s apart, then laps of 9 s: a weak hump 4 s into a lap
// is none, and a weak pass where one is due is one.
void autoLapGrows() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Auto);
    Trace t;
    t.points = {{0, -3}};
    const double passes[] = {5, 8, 17, 26, 35, 44, 53};
    for (double at : passes) {
        t.pass(at, -3, at == 44 ? 13 : 25);
        if (at == 26) t.pass(30, -3, 13);
    }
    const std::vector<Pass> found = play(d, t, 0, 56);
    CHECK(found.size() == 7);
    for (size_t k = 0; k < found.size() && k < 7; ++k) CHECK(fabs(found[k].us / 1e6 - passes[k]) < 0.03);
}

// One pass missed before a break and one after it are not two long laps in a
// row: the weak pass at 173 s is still due.
void autoLapOverABreak() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Auto);
    Trace t;
    t.points = {{0, -3}};
    const double passes[] = {5, 11, 17, 23, 35, 155, 167, 173, 179, 185};
    for (double at : passes) t.pass(at, -3, at == 173 ? 13 : 25);
    const std::vector<Pass> found = play(d, t, 0, 188);
    CHECK(found.size() == 10);
    for (size_t k = 0; k < found.size() && k < 10; ++k) CHECK(fabs(found[k].us / 1e6 - passes[k]) < 0.03);
}

// A pass held back from before a LiveTime race is not handed to it.
void autoBeforeLiveTime() {
    for (bool race : {false, true}) {
        detect::Detector d;
        d.begin();
        d.setMode(detect::Mode::Auto);
        Trace t;
        t.points = {{0, -3}};
        for (int k = 0; k < 4; ++k) t.pass(5 + 10 * k, -3, 25);
        laprf::PassFinder::Pass p;
        std::vector<double> at;
        for (uint64_t us = 0; us < 40000000; us += 2000) {
            d.tick(us, true, race && us > 10000000);
            if (d.sample(0, (uint16_t)wireOf(t.at(us / 1e6)), us, 2300, &p)) at.push_back(p.peakUs / 1e6);
        }
        CHECK(at.size() == (race ? 3u : 4u) && at.size() && fabs(at[0] - (race ? 15 : 5)) < 0.05);
    }
}

// Manual says so when it finds other passes than there seem to be.
void unsure() {
    Trace t;
    t.points = {{0, -3}};
    for (int k = 0; k < 8; ++k) {
        t.pass(5 + 10 * k, -3, 30);
        t.pass(10 + 10 * k, -3, 15);
    }
    for (float threshold : {(float)wireOf(22), (float)wireOf(40), (float)wireOf(8)}) {
        detect::Detector d;
        d.begin();
        laprf::PassFinder::Pass p;
        for (uint64_t us = 0; us < 80000000; us += 2000) d.sample(0, (uint16_t)wireOf(t.at(us / 1e6)), us, threshold, &p);
        const bool right = threshold == (float)wireOf(22);
        CHECK(d.view(0).state == (right ? detect::SeatState::Ok : detect::SeatState::Unsure));
        CHECK(d.view(0).held == 0 && d.holding(0, 80000000) == 0);
    }
}

// Thresholds under the noise, with the levels of a real timer in a room: 512
// to 592 with nothing in the air, one start 556. Manual never sees the signal
// low, so no pass ends and none is counted: the seat says so, with a floor to
// set it from. Auto and Tuned do not use the threshold.
void underNoise() {
    struct Try {
        float threshold;
        bool nearAtStart;   // a drone beside the timer for its first 2 s
    };
    for (Try with : {Try{556, false}, Try{517, false}, Try{468, false}, Try{468, true}, Try{960, false}, Try{960, true}}) {
        for (detect::Mode mode : {detect::Mode::Manual, detect::Mode::Auto, detect::Mode::Tuned}) {
            detect::Detector d;
            d.begin();
            d.setMode(mode);
            if (mode == detect::Mode::Tuned) CHECK(d.setPeak(0, 512 + 30 * 64));
            Random rnd;
            laprf::PassFinder::Pass p;
            std::vector<double> at;
            detect::SeatState before = detect::SeatState::Off;   // the first pass
            for (uint64_t us = 0; us < 100000000; us += 2000) {
                const double t = us / 1e6, from = fabs(fmod(t, 10) - 5);   // past the gate at 5, 15, 25 ... s
                double wire = 512 + 80 * rnd.uniform();
                const double drone = 512 + 64 * (30 - 20 * log10(sqrt(1 + 225 * from * from)));
                if (t >= 2 && drone > wire) wire = drone;
                if (with.nearAtStart && t < 2) wire = 2000;
                if (us == 2500000) d.stop(0, true);   // a race starts
                if (us == 4000000) before = d.view(0).state;
                if (d.sample(0, (uint16_t)wire, us, with.threshold, &p)) at.push_back(p.peakUs / 1e6);
            }
            const bool under = with.threshold < 592;
            size_t right = 0;
            for (double x : at) right += fabs(fmod(x, 10) - 5) < 0.05;
            const detect::SeatView v = d.view(0);
            printf("  start %4.0f of a noise of 512-592%s, %-6s: %zu of 10 passes, %zu others, %s, floor %.0f\n", with.threshold,
                   with.nearAtStart ? ", a drone near" : "", detect::modeName(mode), right, at.size() - right,
                   detect::stateName(v.state), v.floor);
            if (mode == detect::Mode::Manual && under) {
                CHECK(at.empty() && before == detect::SeatState::Unsure && v.state == detect::SeatState::Unsure);
            } else {
                CHECK(before == (mode == detect::Mode::Auto ? detect::SeatState::Learning : detect::SeatState::Ok));
                CHECK(right == 10 && at.size() - right <= (with.nearAtStart ? 1u : 0u) && v.state == detect::SeatState::Ok);
            }
            CHECK(v.floor >= 500 && v.floor <= 600);
        }
    }
}

// The passes' times in seconds, of a drone that passes the gate at each of
// `at`, so strong.
struct Gate {
    double s, db;
};
std::vector<double> timesOf(detect::Detector& d, const std::vector<Gate>& at, double fromS, double toS) {
    Trace t;
    t.points = {{0, -3}};
    for (const Gate& g : at) t.pass(g.s, -3, g.db);
    std::vector<double> out;
    for (const Pass& p : play(d, t, fromS, toS)) out.push_back(p.us / 1e6);
    return out;
}
bool sameTimes(const std::vector<double>& found, const std::vector<Gate>& at) {
    if (found.size() != at.size()) return false;
    for (size_t i = 0; i < at.size(); ++i)
        if (fabs(found[i] - at[i].s) > 0.05) return false;
    return true;
}

// After a break of any length every lap counts as before it, also with
// another VTX power, after a lone pass, or after several breaks.
void breaks() {
    for (detect::Mode m : {detect::Mode::Auto, detect::Mode::Tuned})
        for (int before : {1, 2, 5})
            for (double change : {0.0, -12.0, 12.0}) {
                detect::Detector d;
                d.begin();
                d.setMode(m);
                std::vector<Gate> all, due;
                double s = 0, db = 25;
                auto flight = [&](int laps, bool counts) {
                    for (int k = 0; k < laps; ++k) {
                        all.push_back({s += 9, db});
                        if (counts) due.push_back(all.back());
                    }
                };
                // A pass alone is no lap: it counts only once another like it came.
                flight(before, before > 1 || change == 0);
                for (double minutes : {1.0, 5.0, 20.0, 60.0}) {
                    s += minutes * 60;
                    db += change;
                    flight(4, true);
                    change = -change;
                }
                CHECK(sameTimes(timesOf(d, all, 0, s + 3), due));
                CHECK(d.view(0).state == detect::SeatState::Ok && d.view(0).held == 0);
            }
}

// Set down near the timer long before the flight: that hump tells how strong a
// pass is, so the first of the flight counts at once, but it is not one itself.
void longBeforeTheFlight() {
    for (double agoS : {60.0, 89.0, 91.0, 3000.0}) {
        detect::Detector d;
        d.begin();
        d.setMode(detect::Mode::Auto);
        const std::vector<Gate> all = {{9, 27}, {9 + agoS, 29}, {14 + agoS, 28}, {19 + agoS, 27}};
        const std::vector<Gate> due(all.begin() + (agoS > 90), all.end());
        CHECK(sameTimes(timesOf(d, std::vector<Gate>(all.begin(), all.begin() + 2), 0, all[1].s + 2.5),
                        std::vector<Gate>(due.begin(), due.end() - 2)));
        CHECK(d.view(0).state == detect::SeatState::Ok && d.view(0).held == 0);
        detect::Detector whole;
        whole.begin();
        whole.setMode(detect::Mode::Auto);
        CHECK(sameTimes(timesOf(whole, all, 0, all[3].s + 3), due));
    }
}

// One drone in a room, tops and lap times as in a real flight there. The next
// race channel heard it 25 dB weaker, at the same moments: no passes of its own.
void leakInARoom() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Auto);
    Trace own;
    own.points = {{0, -1}};
    for (const Gate& g : {Gate{4, 42}, Gate{14.3, 42}, Gate{22.2, 41}, Gate{30.2, 41}, Gate{38, 42}}) own.pass(g.s, 3, g.db);
    laprf::PassFinder::Pass p;
    Random random;
    unsigned found[2] = {};
    for (uint64_t us = 0; us < 42000000; us += 2000) {
        const double t = us / 1e6;
        found[0] += d.sample(0, (uint16_t)(wireOf(own.at(t)) + 32 * random.gauss()), us, 2300, &p);
        found[1] += d.sample(1, (uint16_t)(wireOf(std::max(-1.0, own.at(t + 0.001) - 25)) + 32 * random.gauss()), us + 1000, 2300, &p);
    }
    CHECK(found[0] == 5 && found[1] == 0);
}

// Times and tops of a real flight in a room, where the signal was gone for a
// moment just after a pass and came back 1.2 s later: no second pass.
void hiddenJustAfterAPass() {
    for (detect::Mode m : {detect::Mode::Auto, detect::Mode::Tuned}) {
        detect::Detector d;
        d.begin();
        d.setMode(m);
        const std::vector<Gate> laps = {{4, 37.9}, {8.63, 40.2}, {13.96, 36.9}, {18.39, 36.9}, {23.05, 38.9}, {33.43, 37.8}, {38, 38}};
        std::vector<Gate> heard = laps;
        heard.insert(heard.begin() + 5, {24.26, 36.4});
        CHECK(sameTimes(timesOf(d, heard, 0, 41), laps));
    }
}

// Two passes very close to the timer, then laps 10 dB weaker at an uneven
// pace: from the third on they count, and those before it too. The strengths
// and the pace are like in a real flight.
void unevenAfterTwoCloseOnes() {
    for (detect::Mode m : {detect::Mode::Auto, detect::Mode::Tuned}) {
        detect::Detector d;
        d.begin();
        d.setMode(m);
        const std::vector<Gate> all = {{4, 41},    {13, 39},   {27, 40},   {33, 52},   {42, 50},  {62, 39},
                                       {80, 40.5}, {86, 38.5}, {104, 39.5}, {111, 40}, {128, 39}, {135, 40}};
        CHECK(sameTimes(timesOf(d, all, 0, 138), all));
        CHECK(d.view(0).state == detect::SeatState::Ok && d.view(0).held == 0);
    }
}

// A weak pilot goes through the gate while a stronger one, 24 dB over them,
// comes to it, leaves it or waits by it: every pass counts.
void besideAStrongerOne() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Auto);
    Trace weak, strong;
    weak.points = strong.points = {{0, -1}};
    for (int k = 0; k < 8; ++k) weak.pass(5 + 8 * k, -1, 22);
    for (int k = 0; k < 8; k += 2) {
        strong.points.insert(strong.points.end(), {{3 + 8 * k, 5}, {4.5 + 8 * k, 46}, {6.5 + 8 * k, 46}, {7.5 + 8 * k, 5}});
        strong.pass(14 + 8 * k, 5, 46);
    }
    laprf::PassFinder::Pass p;
    unsigned found = 0;
    for (uint64_t us = 0; us < 66000000; us += 2000) {
        d.sample(0, (uint16_t)wireOf(strong.at(us / 1e6)), us, 2300, &p);
        found += d.sample(1, (uint16_t)wireOf(weak.at(us / 1e6)), us + 1000, 2300, &p);
    }
    CHECK(found == 8);
}

// One pilot takes a break while another flies on.
void breakWhileOthersFly() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Auto);
    Trace flies, rests;
    flies.points = rests.points = {{0, -3}};
    for (int k = 0; k < 80; ++k) flies.pass(6 + 10 * k, -3, 45);
    int own = 0;
    for (int k = 0; k < 80; ++k) {
        const bool on = k < 4 || k > 70;
        rests.pass(6 + 10 * k, -3, 9);   // the other's leak
        if (on) rests.pass(10 + 10 * k, -3, 22);
        own += on;
    }
    laprf::PassFinder::Pass p;
    int found[2] = {};
    for (uint64_t us = 0; us < 805000000; us += 2000) {
        found[0] += d.sample(0, (uint16_t)wireOf(flies.at(us / 1e6)), us, 2300, &p);
        found[1] += d.sample(1, (uint16_t)wireOf(rests.at((us + 1000) / 1e6)), us + 1000, 2300, &p);
    }
    CHECK(found[0] == 80 && found[1] == own);
}

// A pass much weaker than the others shows as held back, and is handed over
// once the next one shows that it came when one was due. One between them is not.
void weakPass() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Auto);
    const std::vector<Gate> all = {{10, 30}, {20, 30}, {30, 30}, {35, 19}, {40, 30}, {50, 19}, {60, 30}, {70, 30}};
    std::vector<double> found = timesOf(d, all, 0, 52);
    CHECK(sameTimes(found, {{10, 0}, {20, 0}, {30, 0}, {40, 0}}));
    CHECK(d.view(0).held == 1 && d.view(0).state == detect::SeatState::Ok);
    CHECK(fabs(d.view(0).heldTop - wireOf(19)) < 64);
    // A round that began before it waits for it, a later one does not, and none for ever.
    CHECK(d.holding(45000000, 52000000) == 1 && d.holding(51000000, 52000000) == 0 && d.holding(45000000, 200000000) == 0);
    found = timesOf(d, all, 52, 75);
    CHECK(sameTimes(found, {{50, 0}, {60, 0}, {70, 0}}));
    CHECK(d.view(0).held == 0 && isnan(d.view(0).heldTop) && d.holding(0, 75000000) == 0);
}

// A drone carried about teaches Auto nothing: its level comes and goes slowly.
void carriedAbout() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Auto);
    Trace t;
    t.points = {{0, -3}};
    for (int k = 0; k < 10; ++k) t.points.insert(t.points.end(), {{5.0 + 20 * k, 0}, {13.0 + 20 * k, 22}, {21.0 + 20 * k, 0}});
    CHECK(play(d, t, 0, 205).empty());
    CHECK(d.view(0).state == detect::SeatState::Learning && d.view(0).held == 0);
}

// After a fly-through a slow first pass counts at once when it is as strong
// as the fly-through was. A drone carried farther away does not.
void slowFirstPass() {
    for (double top : {30.0, 22.0}) {
        detect::Detector d;
        d.begin();
        d.setMode(detect::Mode::Tuned);
        CHECK(d.setPeak(0, (uint16_t)wireOf(30)));
        Trace t;
        t.points = {{0, 0}, {5, 0}, {13, top}, {21, 0}};
        const std::vector<Pass> found = play(d, t, 0, 25);
        CHECK(found.size() == (top == 30 ? 1 : 0));
        if (found.size() == 1) CHECK(fabs(found[0].us / 1e6 - 13) < 0.3);
    }
}

// A fly-through much weaker or stronger than the passes, on a course that comes
// near once more in every lap, 16 dB under the gate: the passes put it right.
void badFlyThrough() {
    std::vector<Gate> laps, all;
    for (int k = 0; k < 10; ++k) {
        laps.push_back({15.0 + 10 * k, 30});
        all.push_back(laps.back());
        all.push_back({20.0 + 10 * k, 14});
    }
    for (double top : {12.0, 45.0}) {
        detect::Detector d;
        d.begin();
        d.setMode(detect::Mode::Tuned);
        CHECK(d.setPeak(0, (uint16_t)wireOf(top)));
        std::vector<double> found = timesOf(d, all, 0, 120);
        // The rise after the first pass is as strong as the weak fly-through.
        if (top < 30 && found.size() > 1 && fabs(found[1] - 20) < 0.05) found.erase(found.begin() + 1);
        CHECK(sameTimes(found, laps));
        CHECK(fabs(d.view(0).peak - wireOf(30)) < 2 * kDb);
    }
}

// A fly-through somewhat too strong: the laps are held back until one is near
// enough to it. Then all of them count, and those after them at once.
void strongFlyThrough() {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Tuned);
    CHECK(d.setPeak(0, (uint16_t)wireOf(39)));
    const std::vector<Gate> all = {{8, 33}, {15, 29.5}, {22, 29}, {29, 33}, {36, 29.5}, {43, 29.5}, {50, 30}};
    CHECK(sameTimes(timesOf(d, all, 0, 31), {{8, 0}, {15, 0}, {22, 0}, {29, 0}}));
    CHECK(sameTimes(timesOf(d, all, 31, 52), {{36, 0}, {43, 0}, {50, 0}}));
}

// Three rises alike and a lap apart, far under the fly-through: a drone that
// flies about there, no passes. Four are: the VTX has another power.
void farUnderTheFlyThrough() {
    for (double under : {9.0, 15.0}) {
        detect::Detector d;
        d.begin();
        d.setMode(detect::Mode::Tuned);
        CHECK(d.setPeak(0, (uint16_t)wireOf(35)));
        std::vector<Gate> all;
        for (int k = 0; k < 6; ++k) all.push_back({10.0 + 10 * k, 35 - under});
        const std::vector<Gate> three(all.begin(), all.begin() + 3);
        CHECK(sameTimes(timesOf(d, all, 0, 32), under < 10 ? three : std::vector<Gate>()));
        CHECK(d.view(0).held == (under < 10 ? 0 : 3));
        CHECK(timesOf(d, all, 32, 62).size() == (under < 10 ? 3 : 6));
    }
}

// Calibration belongs to Tuned; leaving it ends a step under way.
void calibrationOnlyTuned() {
    detect::Detector d;
    d.begin();
    CHECK(!d.calibrate(1, detect::Step::Fly, 0) && d.view(0).cal == detect::Cal::Idle);
    CHECK(d.calibrate(1, detect::Step::Cancel, 0));
    d.setMode(detect::Mode::Tuned);
    CHECK(d.calibrate(1, detect::Step::Fly, 0) && d.view(0).cal == detect::Cal::Fly);
    d.setMode(detect::Mode::Auto);
    CHECK(d.view(0).cal == detect::Cal::Idle && !d.calibrate(1, detect::Step::Fly, 0));
}

// Round a small room the signal hardly falls between two passes, too little
// for a new hump: the second has its own time, high or low. But the slope of a
// pass that flutters over the threshold is that pass still.
void hardlyFalls() {
    struct Case { double low, top, ms; bool pass; };
    for (const Case& c : {Case{2100, 2650, 300, true}, Case{2000, 2500, 300, true}, Case{2100, 2400, 300, true}, Case{2100, 2650, 40, true}, Case{2100, 2400, 40, false}}) {
        Ramp run;
        auto& got = run.got;
        run(1000, 1000, 1000), run(1000, 2800, 300);
        const uint64_t first = run.us;
        run(2800, c.low, 300), run(c.low, c.low, 1700 - c.ms), run(c.low, c.top, c.ms);
        const uint64_t second = run.us;
        run(c.top, c.low, c.ms), run(c.low, c.low, 5000);
        CHECK(got.size() == 2);
        if (got.size() != 2) continue;
        CHECK(llabs((long long)(got[0].peakUs - first)) < 30000);
        if (c.pass) CHECK(llabs((long long)(got[1].peakUs - second)) < 30000);
        else CHECK(got[1].peakUs == got[0].peakUs);   // no lap: under any minimum lap
    }
}

// A pass every ten seconds, top high, and one that only just gets over the
// threshold before each, on the drone's way to the gate: it is no pass, and the
// real one is not kept waiting. But a weak one alone is a pass, with its time.
void weakOneWaits() {
    const auto pass = [](Ramp& run, double top) {   // half a second, from the noise and back
        run(1000, top, 250);
        const uint64_t us = run.us;
        run(top, 1000, 250);
        return us;
    };
    const auto at = [](const laprf::PassFinder::Pass& p, uint64_t us) { return llabs((long long)(p.peakUs - us)) < 20000; };
    for (double beforeMs : {1100.0, 2500.0, 3500.0}) {
        Ramp run;
        for (int lap = 0; lap < 8; ++lap) {
            run(1000, 1000, 9000 - beforeMs);
            pass(run, lap == 5 ? 2550 : 2400);
            run(1000, 1000, beforeMs - 500);
            const uint64_t us = pass(run, 3000);
            run(1000, 1000, 500);
            CHECK(run.got.size() == (size_t)lap + 1 && at(run.got.back(), us) && run.got.back().peak > 2950);
        }
    }

    Ramp run;
    laprf::PassFinder::Pass p;
    run(1000, 1000, 1000);
    for (int lap = 0; lap < 3; ++lap) pass(run, 3000), run(1000, 1000, 9500);
    CHECK(run.got.size() == 3 && !run.d.holding(0, run.us));
    uint64_t us = pass(run, 2600);
    run(1000, 1000, 3000);
    CHECK(run.got.size() == 3 && run.d.holding(us - 100000, run.us) == 1 && !run.d.holding(us + 100000, run.us));
    run(1000, 1000, 1500);
    CHECK(run.got.size() == 4 && at(run.got[3], us) && !run.d.holding(0, run.us));
    // Another as weak a lap later: the drone is weaker now. The next is told at once.
    run(1000, 1000, 5000);
    pass(run, 2600);
    run(1000, 1000, 9500);
    us = pass(run, 2600);
    run(1000, 1000, 500);
    CHECK(run.got.size() == 6 && at(run.got[5], us));
    // Its seat is changed while it waits, and while one before it does.
    run(1000, 1000, 9000);
    us = pass(run, 2310);
    CHECK(run.d.holding(0, run.us) == 1 && run.d.last(0, &p) && at(p, us) && !run.d.last(0, &p) && !run.d.holding(0, run.us));
    // On another channel there is no usual one yet.
    run.d.retuned(0);
    run(1000, 1000, 2000);
    us = pass(run, 2600);
    run(1000, 1000, 500);
    CHECK(run.got.size() == 7 && at(run.got[6], us));
    // LiveTime's race starts while a weak one from before it waits.
    run(1000, 1000, 9000);
    pass(run, 2310);
    run(1000, 1000, 2500);
    run.d.tick(run.us, false, true);
    run(1000, 1000, 5000);
    CHECK(run.got.size() == 7 && !run.d.holding(0, run.us));

    // Round a small room, every third lap weak and a lap apart: each is one.
    Ramp room;
    room(1000, 1000, 1000);
    for (int lap = 0; lap < 20; ++lap) pass(room, lap % 3 == 2 ? 2650 : 3000), room(1000, 1000, 1500);
    room(1000, 1000, 5000);
    CHECK(room.got.size() == 20);
}

// A drone that stays by the gate, its signal over the threshold again and again.
// One pass is told for the stay, and one when it leaves through the gate. A lap
// much shorter than the pilot's others is told, but as doubtful.
void oneStay() {
    const auto pass = [](Ramp& run, double top) {
        run(1000, top, 250);
        run(top, 1000, 250);
    };
    const auto doubted = [](const Ramp& run, size_t from) {
        int n = 0;
        for (size_t i = from; i < run.got.size(); ++i) n += run.got[i].peak & laprf::kDoubt;
        return n;
    };
    const auto laps = [&](Ramp& run) {   // four, the signal gone between them
        run(1000, 1000, 1000);
        for (int lap = 0; lap < 4; ++lap) pass(run, 3000), run(1000, 1000, 9500);
        CHECK(run.got.size() == 4 && !doubted(run, 0));
    };
    const auto stay = [](Ramp& run, double top, int times) {   // from where the drone came in to there
        for (int i = 0; i < times; ++i) run(top, 1800, 300), run(1800, top, 300);
    };
    for (double top : {2500.0, 2700.0, 2950.0}) {
        // It lands beside the gate, lies there for a minute and is switched off.
        Ramp lands;
        laps(lands);
        lands(1000, top, 500);
        stay(lands, top, 100);
        lands(top, 1000, 50);
        lands(1000, 1000, 10000);
        CHECK(lands.got.size() == 5 || (top > 2900 && lands.got.size() == 6));   // it could have left through the gate
        // Or takes off through it, and flies on.
        Ramp on;
        laps(on);
        on(1000, top, 500);
        stay(on, top, 100);
        on(top, 1800, 300);
        on(1800, 3000, 300);
        const uint64_t us = on.us;
        on(3000, 1000, 250);
        on(1000, 1000, 9500);
        CHECK(on.got.size() == 6 && llabs((long long)(on.got[5].peakUs - us)) < 20000);
        CHECK(!doubted(on, 5) || top > 2900);   // hardly stronger than what came before it
        for (int lap = 0; lap < 3; ++lap) pass(on, 3000), on(1000, 1000, 9500);
        CHECK(on.got.size() == 9 && !doubted(on, 6));
    }

    // Round a small room the signal is never gone, and each is a lap.
    for (double lapMs : {1500.0, 3000.0, 6000.0}) {
        Ramp room;
        room(1000, 1900, 1000);
        for (int lap = 0; lap < 20; ++lap) room(1900, 3000, 250), room(3000, 1900, 250), room(1900, 2050, lapMs - 500), room(2050, 1900, 1);
        CHECK(room.got.size() == 20 && !doubted(room, 0));
    }

    // Laps of 10 s and then a short way round: all are told, the first of them doubtful.
    for (double lapMs : {3000.0, 5000.0, 7000.0}) {
        Ramp run;
        laps(run);
        for (int lap = 0; lap < 10; ++lap) pass(run, 3000), run(1000, 1000, lapMs - 500);
        CHECK(run.got.size() == 14 && doubted(run, 4) <= 4 && !doubted(run, 11));
        CHECK(!(run.got[4].peak & laprf::kDoubt) && (run.got[5].peak & laprf::kDoubt) == (lapMs < 6000));
    }
    // The threshold is moved while a drone comes in: the rest of its pass is no stay.
    Ramp moved;
    laps(moved);
    moved(1000, 2500, 200);
    moved.d.stop(0, true);
    moved(2500, 2600, 50);
    moved(2600, 1000, 250);
    moved(1000, 1000, 9500);
    CHECK(moved.got.size() == 5);
    // One lap says nothing of what is usual, two do.
    for (int known : {1, 2}) {
        Ramp run;
        run(1000, 1000, 1000);
        for (int lap = 0; lap <= known; ++lap) pass(run, 3000), run(1000, 1000, lap < known ? 9500 : 2500);
        pass(run, 3000);
        run(1000, 1000, 2500);
        CHECK((int)run.got.size() == known + 2 && doubted(run, 0) == (known == 2) && doubted(run, known + 1) == (known == 2));
    }
    // A race: what was flown before it says nothing of its laps.
    Ramp race;
    laps(race);
    race.d.tick(race.us, false, true);
    for (int lap = 0; lap < 10; ++lap) pass(race, 3000), race(1000, 1000, 3500);
    CHECK(race.got.size() == 14 && !doubted(race, 4));
}

struct Flown { double s, top; };
// Two seats in a round that starts at 0, as timing.cpp and race.cpp have it: what
// each passed, when the round was over, and the time it ended at.
struct InRound {
    racelogic::Session session;
    std::vector<laprf::PassFinder::Pass> told[2];
    double worstWait = 0, overS = 0, endS = 0;
    InRound(const std::vector<Flown> (&flown)[2], const racelogic::Format& f, double seconds) {
        detect::Detector d;
        d.begin();
        CHECK(session.setFormat(f) && session.start(10000, 0));
        for (uint64_t ms = 9000; ms < 10000 + seconds * 1000 && !overS; ++ms) {
            for (unsigned seat = 0; seat < 2; ++seat) {
                double level = 1000;
                for (const Flown& p : flown[seat]) level = fmax(level, p.top - (p.top - 1000) * fabs(ms / 1e3 - 10 - p.s) / 0.25);
                laprf::PassFinder::Pass p;
                if (!d.sample(seat, (uint16_t)level, ms * 1000, 2300, &p)) continue;
                told[seat].push_back(p);
                worstWait = fmax(worstWait, ms / 1e3 - p.peakUs / 1e6);
                if (session.pass(seat, (uint32_t)(p.peakUs / 1000)) == racelogic::kEnded) overS = ms / 1e3 - 10;
            }
            if (ms % 10 == 0 && session.hold(d.holding(10000000, ms * 1000)) == racelogic::kEnded) overS = ms / 1e3 - 10;
            if (ms % 100 == 0 && session.step((uint32_t)ms, 0, false) == racelogic::kEnded) overS = ms / 1e3 - 10;
        }
        if (overS) endS = session.round(0).endMs / 1e3 - 10;
    }
    bool ended(double at, double by) const { return overS && fabs(endS - at) < 0.03 && overS <= by; }
};

// A weak pass that waits is the last lap of a round, or its first: it counts, at
// its own time, and the round ends, also when a seat never stops being near.
void weakOneInARound() {
    racelogic::Format laps, timed;
    timed.endBy = racelogic::EndBy::Time, timed.mins = 1;
    const auto times = [](const InRound& r, unsigned seat, const std::vector<double>& s) {
        bool same = r.told[seat].size() == s.size();
        for (size_t i = 0; same && i < s.size(); ++i) same = fabs(r.told[seat][i].peakUs / 1e6 - 10 - s[i]) < 0.03;
        return same;
    };
    // The first past the line is weak, and is told after the second: its time is the earlier.
    {
        const std::vector<Flown> two[2] = {{{5, 3000}, {15, 3000}, {25, 3000}, {35, 2500}}, {{6, 3000}, {16, 3000}, {26, 3000}, {35.4, 3000}}};
        const InRound r(two, laps, 100);
        CHECK(r.session.laps(0) == 3 && r.session.laps(1) == 3 && times(r, 0, {5, 15, 25, 35}) && times(r, 1, {6, 16, 26, 35.4}));
        CHECK(r.ended(35.4, 39.1));
    }
    // The last one is.
    {
        const std::vector<Flown> two[2] = {{{5, 3000}, {15, 3000}, {25, 3000}, {35.6, 2500}}, {{6, 3000}, {16, 3000}, {26, 3000}, {35.4, 3000}}};
        const InRound r(two, laps, 100);
        CHECK(r.session.laps(0) == 3 && r.session.laps(1) == 3 && r.ended(35.6, 39.7));
    }
    // The start: a weak one before the first real pass is none, and one alone is.
    {
        const std::vector<Flown> two[2] = {{{2.5, 2400}, {5, 3000}, {15, 3000}, {25, 3000}, {35, 3000}}, {{6, 2400}, {16, 2400}, {26, 2400}, {36, 2400}}};
        const InRound r(two, laps, 100);
        CHECK(r.session.laps(0) == 3 && r.session.laps(1) == 3 && times(r, 0, {5, 15, 25, 35}) && times(r, 1, {6, 16, 26, 36}));
        CHECK(r.ended(36, 40.1));
    }
    // One of them stays by the gate and never stops being heard: the round still ends.
    {
        std::vector<Flown> two[2] = {{{5, 3000}, {15, 3000}, {25, 3000}, {35, 3000}}, {{6, 3000}, {16, 3000}}};
        for (double s = 22; s < 150; s += 0.35) two[1].push_back({s, 2500});
        const InRound r(two, laps, 140);
        CHECK(r.session.laps(0) == 3 && r.overS && r.overS < 72.2 && r.told[1].size() <= 8);
    }
    // By time, just after it, and just before the last moment for a last lap; one after that is no lap.
    for (double at : {61.0, 89.0, 91.0}) {
        std::vector<Flown> two[2];
        for (double s = 5; s < 50; s += 10) two[0].push_back({s, 3000}), two[1].push_back({s + 0.5, 3000});
        two[0].push_back({at, 2500}), two[1].push_back({60.5, 3000});
        const InRound r(two, timed, 200);
        CHECK(r.session.laps(0) == (at < 90 ? 5 : 4) && r.session.laps(1) == 5);
        CHECK(at < 90 ? r.ended(at, at + 4.2) : r.ended(90, 97.1));
    }
    // A drone that stands by the gate and gives weak ones without end.
    {
        std::vector<Flown> two[2] = {{{5, 3000}, {15, 3000}, {25, 3000}, {35, 3000}}, {}};
        for (double s = 1; s < 800; s += 1.3) two[1].push_back({s, s < 5 ? 3000. : 2400 + 100 * sin(s)});
        racelogic::Format f = laps;
        f.mins = 1, f.laps = 50;
        const InRound r(two, f, 200);
        CHECK(r.ended(60, 67.1));
    }
    // The signal falls for good, a little for each lap or at once: at most two wait, and none is lost.
    for (bool once : {false, true}) {
        std::vector<Flown> two[2];
        for (int i = 0; i < 20; ++i) two[0].push_back({5. + 7 * i, once ? (i < 5 ? 3300. : 2700) : 3300 - 45. * i});
        racelogic::Format f = laps;
        f.mins = 5, f.laps = 19;
        const InRound r(two, f, 200);
        CHECK(r.session.laps(0) == 19 && r.told[0].size() == 20 && r.ended(138, 138.6) && (once || r.worstWait < 0.6));
    }
}

// Any signal, and modes, seats and thresholds changed at any time: the time of
// a pass is that of a top as high as it says, never one from another channel
// or long before another mode. And Manual loses no crossing that is no flutter
// and far enough from any pass to be a lap, but a weak one with a stronger near,
// and those of a drone that stays by the gate.
void ownTimes() {
    // The middle of a broad top, and that of one which rose again soon after.
    constexpr uint64_t kFar = (detect::kTopUs + detect::kAfterTopUs) / 1000, kHeld = detect::PassJudge::kHoldUs + detect::kSamePassUs;
    int crossings = 0, lost = 0, passes[3] = {}, strange = 0;
    for (uint64_t seed = 1; seed <= 300; ++seed) {
        Random r;
        r.state ^= seed * 0x2545F4914F6CDD1Dull;
        const auto in = [&r](double a, double b) { return a + (b - a) * r.uniform(); };
        detect::Detector d;
        d.begin();
        int mode = (int)(seed % 3);
        d.setMode((detect::Mode)mode);
        d.setPeak(0, 2800);
        std::vector<uint16_t> heard;   // one each millisecond
        // againUs: as high again, the last time. cameUs: the signal came back then, after it had been gone.
        struct Crossing { uint64_t from, end, topUs, againUs, cameUs; uint16_t top; };
        std::vector<Crossing> over;    // Manual's, by the threshold alone
        std::vector<laprf::PassFinder::Pass> got;
        double threshold = 2300, level = 1000, to = 1000;
        uint64_t left = 0, changed = 0, from = 0, topUs = 0, againUs = 0, upUs = 0, cameUs = 0;
        uint16_t highest = 0;
        bool armed = false;
        const bool calm = seed % 2;    // nothing is changed
        for (uint64_t ms = 0; ms < 120000; ++ms) {
            if (!left) left = (uint64_t)in(30, 1500), to = r.uniform() < 0.3 ? level : in(r.uniform() < 0.7 ? 1900 : 900, 3400);
            level += (to - level) / (double)left--;
            const uint64_t us = ms * 1000;
            if (!calm && r.uniform() < 0.0002) {
                const double what = r.uniform();
                laprf::PassFinder::Pass p;
                if (d.last(0, &p) && !mode) got.push_back(p);
                if (what < 0.3) mode = (mode + 1 + (int)in(0, 1.999)) % 3, d.setMode((detect::Mode)mode);
                else if (what < 0.6) d.retuned(0);
                else d.stop(0, false), threshold = in(2000, 2700);
                if (what < 0.3) changed = us > detect::kTopUs ? us - detect::kTopUs : 0;   // a top goes on
                else if (what < 0.6) changed = us;
                from = 0, armed = false;
            }
            const uint16_t wire = (uint16_t)fmax(0, level + 8 * r.gauss()) & ~3;
            heard.push_back(wire);
            const int end = (int)(threshold - detect::kDefaultDrop);
            if (us - upUs >= detect::PassJudge::kAwayUs) cameUs = us;
            if (wire > end) upUs = us;
            if (wire <= end) {
                if (from && !mode) over.push_back({from, us, topUs, againUs, cameUs, highest});
                from = 0, armed = true;
            } else if (wire > (int)threshold) {
                if (armed) from = us, highest = 0;
                armed = false;
            }
            if (from && wire > highest) highest = wire, topUs = us;
            if (wire == highest) againUs = us;
            laprf::PassFinder::Pass p;
            if (!d.sample(0, wire, us, (float)threshold, &p)) continue;
            got.push_back(p);
            ++passes[mode];
            bool top = false;
            const uint64_t at = p.peakUs / 1000;
            const uint16_t peak = laprf::levelOf(p.peak);
            for (uint64_t k = at > kFar ? at - kFar : 0; k <= at + kFar && k <= ms; ++k) top |= heard[k] == peak;
            for (uint64_t k = 0; k <= at && at + k <= ms && !top; ++k)   // or half way between two just as high
                top = heard[at - k] == peak && (heard[at + k] == peak || (at + k < ms && heard[at + k + 1] == peak));
            strange += !top || p.peakUs > us || p.peakUs < changed;
        }
        for (const Crossing& c : over) {
            if (c.end - c.from < detect::kFlutterUs + 5000 || c.end > 113000000) continue;
            ++crossings;
            bool there = false;
            for (const auto& p : got) there |= p.peakUs + detect::kSamePassUs > c.topUs && p.peakUs < c.againUs + detect::kSamePassUs;
            for (const auto& p : got) there |= p.peak >= c.top && p.peakUs + kHeld > c.topUs && p.peakUs < c.againUs + kHeld;
            // Of a stay by the gate one is told: one before it as strong, but for 3 dB, or a stronger one after it.
            for (const auto& p : got) there |= p.peak + 3 * 64 > c.top && p.peakUs >= c.cameUs && p.peakUs < c.topUs;
            for (size_t i = 0; i < over.size(); ++i)
                for (const auto& p : got) there |= over[i].cameUs == c.cameUs && p.peak >= c.top && p.peakUs >= over[i].from && p.peakUs < over[i].end && p.peakUs < c.topUs + kHeld + 2500000;
            lost += !there;
        }
    }
    printf("  own times: %d, %d and %d passes, %d of them strange; %d of Manual's %d crossings lost\n", passes[0], passes[1], passes[2], strange, lost, crossings);
    CHECK(crossings > 1000 && passes[1] > 300 && passes[2] > 300);
    CHECK(!strange && !lost);
}

}  // namespace

// One seat read every millisecond: signal(t) is its power over the noise, dB.
// readsNothing: no reading then, as while the flash is written.
int countedInAuto(double seconds, const std::function<double(double)>& signal,
                  const std::function<bool(double)>& readsNothing = nullptr) {
    detect::Detector d;
    d.begin();
    d.setMode(detect::Mode::Auto);
    Random r;
    double level = 0;
    int n = 0;
    for (uint64_t us = 0; us < (uint64_t)(seconds * 1e6); us += 1000) {
        const double db = signal(us / 1e6);
        if (readsNothing && readsNothing(us / 1e6)) continue;
        level += 0.3 * (10 * log10(1 + pow(10, db / 10)) + r.gauss() - level);
        laprf::PassFinder::Pass p;
        n += d.sample(0, (uint16_t)((level + 8) * 64), us, 4000, &p);
    }
    return n;
}

// Bursts of interference as heard by a timer standing still, 16 dB over the
// noise, alone and two in a row, are no passes; a weak drone that goes by
// close and fast is one every time.
void shortBursts() {
    for (double ms : {3.0, 5.0, 8.0, 10.0})
        CHECK(countedInAuto(300, [=](double t) { return fmod(t, 5) < ms / 1e3 ? 16.0 : -200.0; }) == 0);
    CHECK(countedInAuto(300, [](double t) {
        const double u = fmod(t, 5);
        return u < 0.004 || (u > 0.1 && u < 0.104) ? 16.0 : -200.0;
    }) == 0);
    for (double speed : {20.0, 30.0, 40.0})
        for (double top : {14.0, 20.0, 35.0}) {
            const int n = countedInAuto(60, [=](double t) {
                const double x = speed * (fmod(t, 6) - 3);
                return top - 10 * log10(1 + x * x / (0.3 * 0.3));
            });
            CHECK(n == 10);
        }
}

// Wi-Fi beside the timer: bursts of traffic of 0.1-2 s, on the air for a part
// of the time, 20 dB over the noise.
std::function<double(double)> wifi(double onAir, double packetMs) {
    struct State {
        Random r;
        double next = 0, end = 0, flip = 0;
        bool on = false;
    };
    auto s = std::make_shared<State>();
    return [=](double t) {
        if (t >= s->next) {
            s->flip = t, s->on = false;
            s->end = t + 0.1 * pow(20, s->r.uniform());
            s->next = s->end + 1 + 4 * s->r.uniform();
        }
        for (; s->flip < t; s->on = !s->on)
            s->flip += packetMs / 1e3 * (s->on ? -log(s->r.uniform() + 1e-9) * (1 - onAir) / onAir : 0.5 + s->r.uniform());
        return s->on && t < s->end ? 20.0 : -200.0;
    };
}

// It is no pass, and takes none from a drone that is stronger.
void wifiNearby() {
    for (double onAir : {0.05, 0.1, 0.2, 0.3})
        for (double packetMs : {1.0, 3.0}) {
            CHECK(countedInAuto(300, wifi(onAir, packetMs)) == 0);
            auto air = wifi(onAir, packetMs);
            const int n = countedInAuto(60, [=](double t) {
                const double x = 15 * (fmod(t, 6) - 3);
                return std::max(air(t), 30 - 10 * log10(1 + x * x));
            });
            CHECK(n == 10);
        }
    // Nor with holes of 70 ms in the readings.
    for (double onAir : {0.05, 0.1, 0.2})
        CHECK(countedInAuto(300, wifi(onAir, 3), [](double t) { return fmod(t, 0.5) < 0.07; }) == 0);
}

int main() {
    printf("simulated passes (lap error: worst difference from the true lap time):\n");
    cleanPasses();
    noiseOnly();
    shortBursts();
    wifiNearby();
    multipathNotch();
    lowPassTwoLobes();
    broadNoisyPeak();
    spikeIsNoPass();
    weakAndStrongLinked();
    driftFollowed();
    fullHeat();
    learnsWithoutCalibration();
    waitsByTheGate();
    startsByTheGate();
    flyThroughOnly();
    startPoints();
    linkedAndOwn();
    calibration();
    retuneForgets();
    silentForATurn();
    silentOnTheWayDown();
    guestLeavesNothing();
    guestLeavesOthersAlone();
    storeRoundTrip();
    longPass();
    manualIsPlain();
    manualTimesTheTop();
    manualWaits();
    seatGivenAway();
    thresholdMoved();
    noOldTop();
    hardlyFalls();
    weakOneWaits();
    weakOneInARound();
    oneStay();
    ownTimes();
    autoFromCold();
    autoLearnsAgain();
    autoLapGrows();
    autoLapOverABreak();
    autoBeforeLiveTime();
    unsure();
    underNoise();
    breaks();
    longBeforeTheFlight();
    leakInARoom();
    hiddenJustAfterAPass();
    unevenAfterTwoCloseOnes();
    besideAStrongerOne();
    breakWhileOthersFly();
    weakPass();
    carriedAbout();
    slowFirstPass();
    badFlyThrough();
    strongFlyThrough();
    farUnderTheFlyThrough();
    calibrationOnlyTuned();
    printf("test_detect: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
