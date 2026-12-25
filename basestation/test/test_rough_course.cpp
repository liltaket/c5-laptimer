// PC test: a course of two to five timers against a second reckoning of the
// same rules, made anew from everything told each time. Passes come late, in
// any order, again, with another time or without a channel, from timers that
// say nothing or start again; the course is changed under way; the clock goes
// round. Random, from numbers that can be repeated:
//
//   test_rough_course [flights] [first flight]
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include "../../firmware/test/flights.h"
#include "splits.h"

static int checks = 0, fails = 0;
static void check(bool good, const char* what, int line) {
    ++checks;
    if (good) return;
    ++fails;
    printf("  FAIL %s (%s:%d)\n", what, __FILE__, line);
}
#define CHECK(c) check((c), #c, __LINE__)

namespace {

using namespace course;
using flights::Random;
unsigned upTo(Random& r, unsigned n) { return (unsigned)(r.uniform() * n); }
bool before(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }

struct Fixed : Rules {
    uint32_t base = 0, minLap = 3000, maxLap = 0, roundFrom = 0, roundTo = 0;
    bool round = false, signal = false;
    std::set<uint32_t> off;
    Part at(uint32_t ms) const override {
        Part p;
        p.minLapMs = minLap, p.maxLapMs = maxLap;
        if (round && !before(ms, roundFrom)) {
            p.no = 2;
            if (!before(roundTo, ms)) p.no = 1, p.fromMs = roundFrom, p.signal = signal, p.maxLapMs = 0;
        }
        return p;
    }
    bool out(const Pass& p) const override { return off.count(p.ms); }
};

struct Room : Memory {
    int taken = 0;
    void* take(size_t n) override { return ++taken, malloc(n); }
    void give(void* p) override { --taken, free(p); }
};

struct Real {   // a lap as it should be told
    uint32_t start, end;
    bool open, signal;
    uint16_t mhz;
    Why at[kTimers - 1];
    uint32_t atMs[kTimers - 1];
};

// What the laps are, from all that has been told.
std::vector<Real> reckon(const std::vector<Pass>& told, const Course& c, unsigned seat, const Fixed& rules, uint32_t latest, bool haveLatest,
                         const bool* heard, const uint32_t* heardMs) {
    std::vector<Pass> own;
    for (const Pass& p : told)
        if (p.timer == c.timers[0].id && p.seat == seat && !rules.out(p)) own.push_back(p);
    std::stable_sort(own.begin(), own.end(), [](const Pass& a, const Pass& b) { return before(a.ms, b.ms); });
    std::vector<Real> laps;
    const Pass* last = nullptr;
    uint32_t part = 0;
    auto put = [&](uint32_t start, const Pass* end, bool signal, uint16_t mhz) {
        Real l = {};
        l.start = start, l.open = !end, l.end = end ? end->ms : 0, l.signal = signal, l.mhz = mhz;
        for (unsigned t = 1; t < c.n; ++t) {
            unsigned sure = 0, maybe = 0;
            for (const Pass& p : told) {
                if (p.timer != c.timers[t].id || !before(start, p.ms) || (end && !before(p.ms, end->ms))) continue;
                if (!p.mhz) ++maybe;
                else if (p.mhz == mhz) ++sure, l.atMs[t - 1] = p.ms;
            }
            const bool all = end && heard[t] && !before(heardMs[t], end->ms);
            Why& w = l.at[t - 1];
            w = !mhz ? Why::Unknown : sure > 1 ? Why::Several : maybe ? Why::Unknown : sure ? Why::Ok : all ? Why::None : end ? Why::Waiting : Why::Flying;
            if (w != Why::Ok) l.atMs[t - 1] = 0;
        }
        laps.push_back(l);
    };
    for (const Pass& p : own) {
        const Rules::Part now = rules.at(p.ms);
        if (!last || part != now.no) {
            if (now.signal) {
                if (p.ms - now.fromMs < now.minLapMs) continue;
                put(now.fromMs, &p, true, p.mhz);
            }
        } else {
            const uint32_t gap = p.ms - last->ms;
            if (gap < now.minLapMs) continue;
            if ((!now.maxLapMs || gap <= now.maxLapMs) && (last->mhz == p.mhz || !last->mhz || !p.mhz)) put(last->ms, &p, false, last->mhz ? p.mhz : 0);
        }
        last = &p, part = now.no;
    }
    if (last && haveLatest) {
        const Rules::Part now = rules.at(latest);
        if (now.no == part && (!now.maxLapMs || latest - last->ms <= now.maxLapMs)) put(last->ms, nullptr, false, last->mhz);
    }
    return laps;
}

void flight(uint64_t seed) {
    Random r(seed);
    Fixed rules;
    Room room;
    {
    Splits s(rules, room);
    Course c;
    c.n = 2 + upTo(r, 4);
    for (unsigned i = 0; i < c.n; ++i) c.timers[i].id = i ? 100 + i : (r.uniform() < 0.5 ? 0 : 7), c.timers[i].dm = r.uniform() < 0.5 ? 0 : 10 + upTo(r, 3000);
    CHECK(s.set(c));
    const uint32_t from = r.uniform() < 0.5 ? 5000 : (uint32_t)(0u - upTo(r, 200000));
    rules.minLap = r.uniform() < 0.2 ? 0 : 1000 + upTo(r, 5000);
    rules.maxLap = r.uniform() < 0.5 ? 0 : 20000 + upTo(r, 60000);
    if (r.uniform() < 0.5) rules.round = true, rules.signal = r.uniform() < 0.5, rules.roundFrom = from + upTo(r, 60000), rules.roundTo = rules.roundFrom + upTo(r, 100000);
    // Everything that will be told, in the order in which it is.
    struct Due {
        double at;
        Pass p;
    };
    std::vector<Due> all;
    const unsigned pilots = 1 + upTo(r, 4), silent = r.uniform() < 0.3 ? 1 + upTo(r, c.n - 1) : 99;
    const bool twoOnOne = r.uniform() < 0.1;
    uint16_t ids[kTimers] = {};
    for (unsigned k = 0; k < pilots; ++k) {
        const uint16_t mhz = (uint16_t)(5658 + 37 * (twoOnOne ? 0 : k));
        double t = 1000 + r.in(0, 20000);
        for (unsigned lap = 0; lap < 12 && all.size() < 200; ++lap) {
            const double lapMs = r.in(4000, 25000);
            for (unsigned i = 0; i < c.n; ++i) {
                if (r.uniform() < 0.05) continue;   // not seen
                for (int again = r.uniform() < 0.05 ? 2 : 1; again; --again) {
                    Pass p;
                    p.timer = c.timers[i].id, p.id = ++ids[i], p.boot = 1;
                    p.ms = from + (uint32_t)(t + lapMs * i / c.n + r.in(-40, 40) + (again - 1) * 700);
                    p.mhz = r.uniform() < 0.05 ? 0 : mhz;
                    p.seat = (uint8_t)k, p.offCm = (uint16_t)(r.uniform() < 0.5 ? 0 : 176);
                    if (i == silent) continue;
                    const double late = r.uniform() < 0.8 ? r.in(20, 600) : r.in(600, 40000);
                    all.push_back({(double)(p.ms - from) + late, p});
                    if (r.uniform() < 0.1) all.push_back({(double)(p.ms - from) + late + r.in(0, 9000), p});   // the same again
                    if (r.uniform() < 0.05) p.ms += upTo(r, 60), all.push_back({(double)(p.ms - from) + late + r.in(10, 9000), p});   // corrected
                }
            }
            t += lapMs;
        }
    }
    std::sort(all.begin(), all.end(), [](const Due& a, const Due& b) { return a.at < b.at; });
    std::vector<Pass> told;
    bool heard[kTimers] = {}, haveLatest = false;
    uint32_t heardMs[kTimers] = {}, latest = 0, n = 0;
    std::map<std::pair<unsigned, uint32_t>, Lap> page;   // what a page holds that asks for what is new
    for (size_t at = 0; at < all.size(); ++at) {
        const Pass& p = all[at].p;
        s.passed(p);
        bool found = false;
        for (Pass& o : told)
            if (o.timer == p.timer && o.id == p.id) {
                const uint16_t mhz = p.mhz ? p.mhz : o.mhz;
                o = p, o.mhz = mhz, found = true;
            }
        if (!found) told.push_back(p);
        if (p.timer == c.timers[0].id && (!haveLatest || before(latest, p.ms))) haveLatest = true, latest = p.ms;
        if (r.uniform() < 0.3) {   // a timer that says up to where it has told: true, as far as what comes later
            const unsigned i = upTo(r, c.n);
            uint32_t ms = from + (uint32_t)all[at].at;
            for (size_t k = at + 1; k < all.size(); ++k)
                if (all[k].p.timer == c.timers[i].id && before(all[k].p.ms, ms)) ms = all[k].p.ms - 1;
            if (i != silent && !before(ms, from)) {
                s.heard(c.timers[i].id, ms);
                if (!heard[i] || before(heardMs[i], ms)) {
                    heard[i] = true, heardMs[i] = ms;
                    if (!i && (!haveLatest || before(latest, ms))) haveLatest = true, latest = ms;
                }
            }
        }
        if (r.uniform() < 0.02 && !told.empty()) {
            const uint32_t ms = told[upTo(r, (unsigned)told.size())].ms;
            if (!rules.off.erase(ms)) rules.off.insert(ms);
            s.rulesChanged();
        }
        if (r.uniform() < 0.3) continue;   // several at once
        s.work();
        while (const Lap* l = s.after(n)) {
            CHECK(l->n > n);
            n = l->n;
            const auto key = std::make_pair((unsigned)l->seat, l->startMs);
            if (l->gone) page.erase(key);
            else page[key] = *l;
        }
        for (unsigned seat = 0; seat < kSeats; ++seat) {
            const std::vector<Real> real = reckon(told, c, seat, rules, latest, haveLatest, heard, heardMs);
            size_t held = 0;
            for (const auto& l : page) held += l.first.first == seat;
            std::set<uint32_t> starts;
            for (const Real& l : real) starts.insert(l.start);
            CHECK(held == starts.size());
            for (const Real& l : real) {
                const auto it = page.find({seat, l.start});
                CHECK(it != page.end());
                if (it == page.end()) continue;
                const Lap& h = it->second;
                if (starts.size() != real.size()) continue;   // two laps from one moment
                CHECK(h.open == l.open && h.signal == l.signal && h.mhz == l.mhz && (l.open || h.endMs == l.end));
                for (unsigned t = 0; t + 1 < c.n; ++t) CHECK(h.at[t] == l.at[t] && h.atMs[t] == l.atMs[t]);
                uint64_t sum = 0;
                bool whole = !l.open;
                for (unsigned k = 0; k < c.n; ++k) {
                    const Leg g = s.leg(h, k);
                    whole &= g.why == Why::Ok;
                    sum += g.ms;
                    if (g.why == Why::Ok) CHECK(g.ms > 0 && (l.open || g.ms <= l.end - l.start));
                }
                if (whole) CHECK(sum == l.end - l.start);
            }
        }
        if (fails > 10) return;
    }
    // Another course, and none.
    c.n = 2;
    CHECK(s.set(c));
    s.work();
    c.n = 0;
    CHECK(s.set(c) && !s.after(n));
    s.passed(all.empty() ? Pass() : all[0].p);
    s.heard(7, 1), s.work();
    }
    CHECK(!room.taken);
}

// More than there is room for: no lap is told wrong, and those there stay.
void flood(uint64_t seed) {
    Random r(seed);
    Fixed rules;
    Room room;
    Splits s(rules, room);
    Course c;
    c.n = 5;
    for (unsigned i = 0; i < 5; ++i) c.timers[i].id = 100 + i;
    CHECK(s.set(c));
    uint32_t t = 0u - 100000u, n = 0;
    std::map<std::pair<unsigned, uint32_t>, std::pair<uint32_t, bool>> page;
    for (uint32_t k = 0; k < 4000; ++k) {
        t += 500 + upTo(r, 1500);
        Pass p;
        p.timer = 100 + k % 5, p.id = (uint16_t)k, p.boot = (uint16_t)(k >> 16), p.ms = t - (r.uniform() < 0.05 ? upTo(r, 400000) : 0);
        p.seat = 0, p.mhz = 5658;
        s.passed(p);
        for (unsigned i = 0; i < 5; ++i) s.heard(100 + i, t);
        s.work();
        while (const Lap* l = s.after(n)) {
            CHECK(l->n > n);
            n = l->n;
            const auto key = std::make_pair((unsigned)l->seat, l->startMs);
            if (l->gone) page.erase(key);
            else page[key] = {l->endMs, l->open};
        }
        unsigned open = 0;
        for (const auto& l : page) open += l.second.second;
        CHECK(open <= 1);
    }
}

}  // namespace

int main(int argc, char** argv) {
    const int n = argc > 1 ? atoi(argv[1]) : 200;
    const uint64_t first = argc > 2 ? strtoull(argv[2], nullptr, 10) : 1;
    for (int i = 0; i < n && fails <= 10; ++i) {
        const int was = fails;
        flight(first + (uint64_t)i);
        if (i % 20 == 0) flood(first + (uint64_t)i);
        if (fails != was) printf("  in flight %llu\n", (unsigned long long)(first + (uint64_t)i));
    }
    printf("test_rough_course: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
