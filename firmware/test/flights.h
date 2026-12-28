// Simulated flights for test_detect_modes.cpp: random closed courses past the
// timer, with fading, waiting, landing, breaks and drones carried about.
// Everything in here is an assumption about real flying, none of it measured.
#pragma once

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <vector>

namespace flights {

struct Random {
    uint64_t s;
    explicit Random(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 0x1234567) {
        for (int i = 0; i < 8; ++i) uniform();
    }
    double uniform() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return (double)(s >> 11) / 9007199254740992.0;
    }
    double in(double a, double b) { return a + (b - a) * uniform(); }
    double gauss() {
        const double a = uniform() + 1e-12, b = uniform();
        return sqrt(-2 * log(a)) * cos(2 * M_PI * b);
    }
};

struct Options {
    double waitM = 0, waitS = 0;   // stands this far from the timer, on, before it takes off
    bool lands = false;            // beside the gate, after the last pass
    bool nulls = false;            // the antenna's null at the gate on some passes
    double ratio = 3.5;            // the rest of the course is at least so many times farther away than the gate
    int powerLap = -1;             // the VTX power changes after this pass
    double powerDb = 0;
    double coldS = 4;              // the first pass this long after power on
    int laps = 8;
    int slowLaps = 0;              // the first laps at 60 % of the speed
    bool beyondGate = false;       // takes off past the gate: most of a lap before the first pass
    double asideM = 0.45;          // how much the distance varies from pass to pass
    int breakLap = -1;             // the VTX is off for a while in the lap after this pass (battery)
    double breakS = 0;
    bool turnsBack = false;        // behind the gate after the first pass, and past it again: the course the other way round
};

struct Flight {
    std::vector<float> db;       // the signal alone, every millisecond
    std::vector<double> gates;   // when it really passed, seconds
    std::vector<double> alone;   // likewise, a pass with no other after it: no lap, so found or not
    double gateDb = 0;           // the mean signal there
};

inline double distance(double x, double y) { return sqrt(x * x + y * y); }

// Reflections, a new pattern every quarter wavelength of flight and stronger
// farther away, and slower shadowing; a drone that stands still hardly fades.
struct Fading {
    double shadow = 0, i = 0, q = 0;
    // One millisecond on, at speed v and distance d: dB.
    double next(Random& r, double v, double d) {
        const double a = std::min(1.0, 1e-3 * (v + 0.3) / 0.013), k = (d < 3 ? 0.16 : 0.45) * 0.7;
        i += -a * i + sqrt(2 * a) * k * r.gauss();
        q += -a * q + sqrt(2 * a) * k * r.gauss();
        const double tau = 0.35 * std::max(1.0, 6 / std::max(v, 0.3));
        shadow += -1e-3 / tau * shadow + sqrt(2e-3 / tau) * (d < 3 ? 1.0 : 2.5) * r.gauss();
        return 20 * log10(distance(1 + i, q) + 0.02) + std::max(-9.0, std::min(6.0, shadow * (d < 3 ? 0.5 : 1)));
    }
};
inline double levelAt(double peakDb, double d) { return peakDb - 21 * log10(std::max(d, 0.3)); }

// peakDb: the signal one metre away. The course and its speed come from r;
// again: flies that course once more, by its own chance.
inline Flight fly(Random& r, const Options& o, double startS, double peakDb, Random* again = nullptr) {
    // A circle bent by harmonics; the timer stands beside its start.
    const int M = 2000;
    const double d0 = r.in(0.8, 3.0);
    std::vector<double> X, Y;
    double length = 0;
    for (int tries = 0;; ++tries) {
        const double R = r.in(9, 28);
        double x[4], y[4], px[4], py[4];
        for (int k = 0; k < 4; ++k) {
            const double a = R / (k + 1.0) * (k ? 0.75 : 1);
            x[k] = r.in(0.4, 1) * a;
            y[k] = r.in(0.4, 1) * a;
            px[k] = r.in(0, 2 * M_PI);
            py[k] = r.in(0, 2 * M_PI);
        }
        X.assign(M, 0);
        Y.assign(M, 0);
        for (int i = 0; i < M; ++i)
            for (int k = 0; k < 4; ++k) {
                const double t = 2 * M_PI * i / M * (k + 1);
                X[i] += x[k] * cos(t + px[k]);
                Y[i] += y[k] * cos(t + py[k]);
            }
        const double dx = X[1] - X[M - 1], dy = Y[1] - Y[M - 1], n = distance(dx, dy);
        const double tx = X[0] - dy / n * d0, ty = Y[0] + dx / n * d0;
        for (int i = 0; i < M; ++i) X[i] -= tx, Y[i] -= ty;
        length = 0;
        for (int i = 0; i < M; ++i) length += distance(X[(i + 1) % M] - X[i], Y[(i + 1) % M] - Y[i]);
        double along = 0, nearest = 1e9;
        for (int i = 0; i < M; ++i) {
            along += distance(X[(i + 1) % M] - X[i], Y[(i + 1) % M] - Y[i]);
            if (std::min(along, length - along) > 12) nearest = std::min(nearest, distance(X[i], Y[i]));
        }
        if (nearest >= o.ratio * distance(d0, 0.5) || tries > 3000) break;
    }

    Flight f;
    double speed = r.in(7, 18);
    if (length / speed < 7) speed = length / 7;
    double t = 0, power = 0;
    const double height = r.in(-0.3, 0.6);
    Random& q = again ? *again : r;
    Fading fading;
    auto put = [&](double db) {
        f.db.push_back((float)db);
        t += 1e-3;
    };
    auto level = [&](double d) { return levelAt(peakDb, d) + power; };
    auto fade = [&](double v, double d) { return fading.next(q, v, d); };
    auto off = [&](double seconds) {
        for (const double end = t + seconds; t < end;) put(-200);
    };

    off(startS);
    for (const double end = t + o.waitS; t < end;) put(level(o.waitM) + fade(0, 3.5));
    double lead = o.beyondGate ? length * 0.93 : o.waitS > 0 ? std::max(3.0, o.waitM) : o.coldS * speed;
    lead = std::min(lead, 0.95 * length);
    double pos = M - M * lead / length;
    double v = o.waitS > 0 ? 1 : speed * 0.6, want = speed, sinceGate = 1e9;
    double aside = 0, null = 0;   // of this pass
    double turnS = o.turnsBack ? q.in(0.7, 1.5) : 0, way = 1;
    while ((int)f.gates.size() <= o.laps) {
        const int i = (int)pos % M;
        const double step = distance(X[(i + 1) % M] - X[i], Y[(i + 1) % M] - Y[i]);
        if (q.uniform() < 0.002) want = speed * q.in(0.75, 1.25);
        const double pace = (int)f.gates.size() <= o.slowLaps && o.slowLaps ? 0.6 : 1;
        v += (want * pace * way - v) * 1e-3 / 0.4;
        const double before = pos;
        pos += v * 1e-3 / std::max(step, 1e-4);
        const int j = (int)pos % M, j2 = (j + 1) % M;
        const double part = pos - floor(pos), x = X[j] + part * (X[j2] - X[j]), y = Y[j] + part * (Y[j2] - Y[j]);
        const double toGate = std::min(fmod(pos, M), M - fmod(pos, M)) * length / M;
        const double near = exp(-(toGate / 6) * (toGate / 6));
        const double d = distance(distance(x, y), 0.4 + height + aside * near);
        double db = level(d) + fade(fabs(v), d);
        if (null > 0) {
            const double dt = toGate / std::max(fabs(v), 1.0) / 0.045;
            db -= null * exp(-dt * dt);
        }
        put(db);
        const double was = sinceGate;
        sinceGate += 1e-3;
        if (floor(before / M) != floor(pos / M)) {
            f.gates.push_back(t);
            sinceGate = 0;
        }
        const int passes = (int)f.gates.size();
        if (was <= 1.5 && sinceGate > 1.5) {
            aside = std::max(-0.4, q.gauss() * o.asideM);
            null = o.nulls && q.uniform() < 0.5 ? q.in(8, 22) : 0;
            if (o.powerLap == passes) power = o.powerDb;
        }
        if (turnS > 0 && passes == 1 && sinceGate > turnS) way = -1, turnS = 0, pos += M * (o.laps + 2.0);
        if (was <= 3 && sinceGate > 3 && o.breakLap == passes) off(o.breakS);
    }
    if (o.lands) {
        const double rest = q.in(1.5, 4), end = t + q.in(5, 15);
        for (double d = d0; t < end;) {
            d += (rest - d) * 1e-3 / 0.35;
            put(level(d) + fade(0.5, 3.5));
        }
    } else {
        double d = d0;
        for (const double end = t + 2.5; t < end;) {
            d = std::min(40.0, d + fabs(v) * 1e-3);
            put(level(d) + fade(fabs(v), d));
        }
    }
    off(3);
    for (double g : f.gates) {
        float best = -300;
        for (int k = -40; k <= 40; ++k) best = std::max(best, f.db[(size_t)std::max(0.0, g * 1000 + k)]);
        f.gateDb += best / f.gates.size();
    }
    return f;
}

// A drone that is on while someone walks about with it, or that flies about
// off the course, nearM to farM from the timer; at the end of f.
inline void carry(Random& r, Flight& f, double peakDb, double seconds, double nearM, double farM, double speed = 1.3) {
    double x = r.in(-15, 15), y = r.in(nearM, farM), toX = x, toY = y, rest = 0;
    Fading fading;
    for (int ms = 0; ms < seconds * 1000; ++ms) {
        const double dx = toX - x, dy = toY - y, left = distance(dx, dy);
        double v = 0;
        if (rest > 0) {
            rest -= 1e-3;
        } else if (left < 0.3) {
            toX = r.in(-15, 15), toY = r.in(nearM, farM);
            rest = speed > 3 ? 0 : r.in(0, 8);
        } else {
            v = speed;
            x += dx / left * v * 1e-3, y += dy / left * v * 1e-3;
        }
        const double d = distance(distance(x, y), 1.2);
        f.db.push_back((float)(levelAt(peakDb, d) + fading.next(r, v, d)));
    }
}

// Flights of one course with breaks between them, so many minutes each: the
// drone is carried away with its VTX on, off, and carried back.
struct Breaks {
    std::vector<double> minutes;
    int before = 4;          // laps before the first break; 0: a pass alone
    double powerDb = 0;      // the VTX is set to another power in every break, and back in the next
    double nearM = 30, farM = 60;   // the pits
    int laps = 4;            // after each break
};
inline Flight fly(Random& r, const Breaks& b, double peakDb) {
    const Random course = r;
    Random chance((uint64_t)(r.uniform() * 1e9));
    Flight all;
    double power = 0, sum = 0;
    size_t passes = 0;
    auto flight = [&](int laps) {
        Random same = course;
        Options o;
        o.laps = laps;
        const Flight f = fly(same, o, 1, peakDb + power, &chance);
        const double at = all.db.size() / 1e3;
        for (double g : f.gates) (laps ? all.gates : all.alone).push_back(at + g);
        all.db.insert(all.db.end(), f.db.begin(), f.db.end());
        sum += f.gateDb * f.gates.size();
        passes += f.gates.size();
    };
    flight(b.before);
    for (double minutes : b.minutes) {
        const double walk = std::min(20.0, minutes * 60 / 3);
        carry(r, all, peakDb + power, walk, b.nearM, b.farM);
        all.db.insert(all.db.end(), (size_t)((minutes * 60 - 2 * walk) * 1000), -200.f);
        power = power != 0 ? 0 : b.powerDb;
        carry(r, all, peakDb + power, walk, b.nearM, b.farM);
        flight(b.laps);
    }
    all.gateDb = sum / passes;
    return all;
}

}  // namespace flights
