// PC test: the channel search (channel_finder.h) and who flies (who_flies.h)
// on an air of anything: transmitters that jump, a receiver that sticks, holes
// in the readings, starts and stops in the middle. Random, from numbers that
// can be repeated:
//
//   test_rough_air [airs] [first air]
//
// Judged is what must hold for any air at all.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "flights.h"
#include "who_flies.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) ++fails, printf("  FAIL %s, air %d (%s:%d)\n", #c, air, __FILE__, __LINE__); } while (0)
static int air = 0;

static bool channel(uint16_t mhz) {
    for (unsigned i = 0; i < find::kChannels; ++i)
        if (find::channelAt(i) == mhz) return true;
    return false;
}

static void judge(const find::View& v, bool active, const char* text, size_t n) {
    CHECK(n && n == strlen(text));
    CHECK(v.count <= 2 && v.left <= 60 && (active || !v.left));
    CHECK(v.state != find::State::Found || v.count == 1);
    CHECK(v.state != find::State::Close || v.count == 2);
    CHECK(v.state != find::State::Off || !active);
    for (unsigned i = 0; i < v.count; ++i) CHECK(channel(find::channelFor(v.signals[i].mhz)));
}

static bool same(const who::View& a, const who::View& b) {
    if (a.count != b.count || a.on != b.on) return false;
    for (unsigned i = 0; i < a.count; ++i)
        if (a.items[i].mhz != b.items[i].mhz || a.items[i].sinceMs != b.items[i].sinceMs) return false;
    return true;
}

int main(int argc, char** argv) {
    const int airs = argc > 1 ? atoi(argv[1]) : 40, first = argc > 2 ? atoi(argv[2]) : 1;
    unsigned most = 0, foundOnes = 0, glances = 0, woken = 0;
    for (air = first; air < first + airs; ++air) {
        flights::Random r((uint64_t)air);
        find::Finder finder;
        who::Watch watch;
        uint64_t us = air % 3 == 0 ? 1 : air % 3 == 1 ? 0xFFFFFFFFull - 60000000 : 90ull * 86400 * 1000000;
        struct { double mhz, db, wide; } sent[12];
        for (auto& s : sent) s = {r.in(5640, 5960), r.uniform() < 0.4 ? r.in(5, 60) : -99, r.in(5, 25)};
        const double noise = r.in(0, 5), jumps = r.uniform() < 0.3 ? 0.02 : 0, holes = r.uniform() < 0.5 ? 1e-5 : 0;
        double stuck = -100;
        auto read = [&](uint16_t mhz) {
            if (r.uniform() < 1e-4) {
                auto& s = sent[(size_t)r.in(0, 11.99)];
                s = {r.in(5640, 5960), r.uniform() < 0.5 ? r.in(5, 60) : -99, r.in(5, 25)};
            }
            if (r.uniform() < 1e-5) stuck = stuck > -90 ? -100 : r.in(-60, 60);
            if (stuck > -90) return (float)stuck;
            if (r.uniform() < jumps) return (float)r.in(-60, 60);
            double p = 1;
            for (const auto& s : sent) p += pow(10, (s.db - 12 * pow((mhz - s.mhz) / s.wide, 2)) / 10);
            return (float)std::min(54.0, 10 * log10(p) + noise * r.gauss());
        };
        who::View was = watch.view(us);
        for (int k = 0; k < 40000; ++k) {
            us += (uint64_t)r.in(200, 2000);
            if (r.uniform() < holes) us += (uint64_t)r.in(1e5, 2e8);
            if (!finder.active() && r.uniform() < 1e-3) finder.start(us);
            if (r.uniform() < 2e-5) finder.stop();
            if (r.uniform() < (watch.on() ? 2e-5 : 1e-3)) watch.on() ? watch.stop() : watch.start(us);
            const uint16_t mhz = finder.next();
            finder.push(mhz, read(mhz), us);
            if (air % 4 == 3 && k / 5000 % 2) {
                const float db = r.uniform() < 0.1 ? NAN : read(watch.glanceAt());
                woken += watch.glance(db, us) == who::Watch::Glance::Here;
                ++glances;
            } else {
                const uint16_t at = watch.next();
                watch.push(at, read(at), us);
            }
            const who::View now = watch.view(us);
            CHECK(now.count <= who::kMost && (now.on || !now.count));
            CHECK(same(now, was) || now.changes != was.changes);
            was = now;
            if (k % 500) continue;
            char text[find::kJsonCap];
            const find::View v = finder.view(us);
            judge(v, finder.active(), text, find::json(v, text, sizeof text));
            foundOnes += v.state == find::State::Found;
            most = std::max<unsigned>(most, now.count);
            for (unsigned i = 0; i < now.count; ++i) {
                char one[who::kJsonCap];
                const size_t n = who::json(now.items[i], one, sizeof one);
                CHECK(n && n == strlen(one) && one[n - 1] == '}');
                CHECK(channel(find::channelFor(now.items[i].mhz)));
                CHECK(now.items[i].sinceMs <= us / 1000);
                for (unsigned j = 0; j < i; ++j) CHECK(now.items[i].mhz != now.items[j].mhz);
            }
        }
    }
    printf("test_rough_air: found in %u looks, %u on the list at most, %u of %u glances woke\n", foundOnes, most, woken, glances);
    printf("test_rough_air: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
