// PC test: every order of starts, stops, passes, clears, changed rules, late
// steps and a LapRF client's race, against the race session and beside a
// second reckoning of the same rules, made from all passes at the end of a
// round. Random, from numbers that can be repeated:
//
//   test_rough_race [sessions] [first session]
#include <stdio.h>
#include <stdlib.h>

#include <vector>

#include "flights.h"
#include "race_logic.h"

static int checks = 0, fails = 0;
static void check(bool good, const char* what, int line) {
    ++checks;
    if (good) return;
    ++fails;
    printf("  FAIL %s (%s:%d)\n", what, __FILE__, line);
}
#define CHECK(c) check((c), #c, __LINE__)

namespace {

using namespace racelogic;
using flights::Random;
unsigned upTo(Random& r, unsigned n) { return (unsigned)(r.uniform() * n); }

struct Pass {
    unsigned seat;
    uint32_t ms;
};

// The laps of a seat in a round, as the page counts them: from its passes.
unsigned lapsOf(const std::vector<Pass>& passes, unsigned seat, const Round& r, bool* done) {
    unsigned laps = 0;
    bool in = false;
    uint32_t last = r.startMs;
    *done = false;
    for (const Pass& p : passes) {
        if (p.seat != seat || (int32_t)(p.ms - r.startMs) < 0 || *done) continue;
        const bool clock = !in && r.holeshot;
        if (!clock && p.ms - last < r.minLapDs * 100u) continue;
        in = true, last = p.ms;
        laps += !clock;
        *done = r.endBy == EndBy::Laps ? laps >= r.laps : (int32_t)(p.ms - r.startMs - r.mins * 60000u) >= 0;
    }
    return laps;
}

void session(uint64_t seed) {
    Random r(seed);
    Session s;
    uint32_t now = r.uniform() < 0.5 ? 1000 : (uint32_t)(0u - upTo(r, 400000));   // near where the clock goes round
    std::vector<Pass> passes;
    uint32_t lastPass[kSeats] = {};
    bool passed[kSeats] = {};
    bool blocked = false;
    unsigned n = 0;   // of the round before
    for (int i = 0; i < 4000; ++i) {
        const State was = s.state();
        const uint32_t changes = s.changes();
        const double what = r.uniform();
        uint8_t e = kNone;
        bool ends = false;
        if (what < 0.45) {
            now += upTo(r, r.uniform() < 0.05 ? 40000 : 900);
            e = s.step(now, upTo(r, 1u << 30), blocked);
        } else if (what < 0.80) {
            // A pass is told up to 2 s after it was, in order for its seat.
            const unsigned seat = upTo(r, r.uniform() < 0.5 ? 2 : 8);
            uint32_t ms = now - upTo(r, r.uniform() < 0.8 ? 600 : 2000);
            if (passed[seat] && (int32_t)(ms - lastPass[seat]) < 1000) continue;
            passed[seat] = true, lastPass[seat] = ms;
            if (s.state() == State::Running || s.state() == State::Finishing) passes.push_back({seat, ms});
            e = s.pass(seat, ms);
        } else if (what < 0.86) {
            const uint32_t delay = r.uniform() < 0.1 ? 60001 : upTo(r, 6000);
            const bool final = r.uniform() < 0.1;
            const bool busy = s.busy();
            const bool did = s.start(now, delay, final, final ? 1 + upTo(r, 5) : 0);
            CHECK(did == (!busy && delay <= kMaxDelayMs));
            if (did) CHECK(s.current()->startMs == now + delay);
        } else if (what < 0.865) {
            const bool ran = was == State::Running || was == State::Finishing;
            const unsigned held = s.roundCount();
            s.stop(now);
            CHECK(s.state() == State::Idle);
            CHECK(s.roundCount() == held - (was == State::Staging));
            ends = ran;
        } else if (what < 0.867) {
            const uint8_t id = s.id();
            const bool did = s.clear();
            CHECK(did == !(was == State::Staging || was == State::Running || was == State::Finishing));
            if (did) CHECK(s.id() != id && !s.roundCount()), n = 0;
        } else if (what < 0.90) {
            Format f;
            f.endBy = r.uniform() < 0.5 ? EndBy::Laps : EndBy::Time;
            f.laps = (uint8_t)upTo(r, 7);
            f.mins = (uint8_t)upTo(r, 3);
            f.holeshot = r.uniform() < 0.5;
            f.autoS = r.uniform() < 0.5 ? 0 : (uint16_t)upTo(r, 40);
            f.minLapDs = (uint16_t)(r.uniform() < 0.3 ? 0 : upTo(r, 80));
            const bool did = s.setFormat(f);
            CHECK(did == (valid(f) && !(was == State::Staging || was == State::Running || was == State::Finishing)));
        } else if (what < 0.91) {
            blocked = r.uniform() < 0.3;
        } else {
            e = s.hold((uint8_t)(r.uniform() < 0.7 ? 0 : upTo(r, 256)));
        }

        const bool runs = s.state() == State::Running || s.state() == State::Finishing;
        const bool ran = was == State::Running || was == State::Finishing;
        if (s.state() != was) CHECK(s.changes() != changes);
        if (e & kStarted) CHECK(was == State::Staging && runs), passes.clear();
        CHECK(!(e & kEnded) || (ran && !runs));
        if (runs) CHECK((int32_t)(now - s.current()->startMs) >= 0 && !s.current()->endMs);
        if (s.state() == State::Staging && was != State::Staging) CHECK(s.current()->n == n + 1);
        if (ran && !runs) {
            const Round& c = s.round(s.roundCount() - 1);
            n = c.n;
            CHECK(c.endMs && (int32_t)(c.endMs - c.startMs) >= 0);
            CHECK((int32_t)(now - c.endMs) >= 0 || c.endMs == 1);
            const uint32_t most = c.mins * 60000u + (c.endBy == EndBy::Time ? kGraceMs : 0);
            // A pass after its last moment counts still, if it is told before the next step.
            bool byPass = false;
            for (const Pass& p : passes) byPass |= p.ms == c.endMs;
            CHECK(ends || blocked || byPass || c.endMs - c.startMs <= most + 2);
            for (unsigned k = 0; k < kSeats; ++k) {
                bool done;
                CHECK(lapsOf(passes, k, c, &done) == s.laps(k));
            }
        }
        // By now it must have come to its end by itself.
        if (runs && s.state() == was && what < 0.45 && !blocked)
            CHECK(now - s.current()->startMs < s.current()->mins * 60000u + (s.current()->endBy == EndBy::Time ? kGraceMs : 0));
        if (fails > 20) return;
    }
    // From wherever it got to, a round can be flown.
    s.stop(now);
    s.step(now, 0, false);
    s.hold(0);
    Format f;
    f.laps = 1, f.minLapDs = 0;
    CHECK(s.setFormat(f));
    CHECK(s.start(now, 0));
    CHECK(s.step(now, 0, false) == kStarted);
    s.pass(3, now + 10);
    CHECK(s.pass(3, now + 2000) == kEnded);
    CHECK(s.state() == State::Idle && s.current()->endMs == (now + 2000 ? now + 2000 : 1));
}

}  // namespace

int main(int argc, char** argv) {
    const int n = argc > 1 ? atoi(argv[1]) : 300;
    const uint64_t first = argc > 2 ? strtoull(argv[2], nullptr, 10) : 1;
    for (int i = 0; i < n && fails <= 20; ++i) {
        const int was = fails;
        session(first + (uint64_t)i);
        if (fails != was) printf("  in session %llu\n", (unsigned long long)(first + (uint64_t)i));
    }
    printf("test_rough_race: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
