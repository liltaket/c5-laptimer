// Rest: when the timer rests and what wakes it (src/rest_logic.h).
#include <stdio.h>
#include <string.h>

#include "rest_logic.h"
#include "saving_logic.h"

static int checks, fails;
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
        }                                                           \
    } while (0)

constexpr int64_t kS = 1000000;
constexpr int64_t kIdleUs = 15 * 60 * kS;   // the default setting
constexpr int kNoise = 116;        // the scan's idle reading
constexpr int kThreshold = 575;    // 2300 wire units, the startup threshold

// Only on battery, with no cable and no race, after kIdleUs of nothing.
static void whenToRest() {
    rest::Policy p;
    CHECK(!p.step(0, true, false, false, kIdleUs));
    CHECK(!p.step(kIdleUs - 1, true, false, false, kIdleUs));
    CHECK(p.step(kIdleUs, true, false, false, kIdleUs) && p.resting());

    // Outside power, a cable or a race wakes it at once and starts the wait again.
    CHECK(!p.step(kIdleUs + kS, false, false, false, kIdleUs));
    CHECK(!p.step(2 * kIdleUs, true, false, false, kIdleUs));
    CHECK(p.step(2 * kIdleUs + kS, true, false, false, kIdleUs));
    CHECK(!p.step(2 * kIdleUs + 2 * kS, true, true, false, kIdleUs));
    CHECK(!p.step(3 * kIdleUs + kS, true, false, false, kIdleUs));
    CHECK(p.step(3 * kIdleUs + 2 * kS, true, false, false, kIdleUs));
    CHECK(!p.step(3 * kIdleUs + 3 * kS, true, false, true, kIdleUs));
    CHECK(!p.step(5 * kIdleUs, true, false, true, kIdleUs));   // never during a race

    // Never on outside power, however long.
    rest::Policy q;
    CHECK(!q.step(10 * kIdleUs, false, false, false, kIdleUs));
    CHECK(!q.step(20 * kIdleUs, true, true, false, kIdleUs));
}

// A pass or a command wakes it and starts the wait again.
static void activityWakes() {
    rest::Policy p;
    CHECK(p.step(kIdleUs, true, false, false, kIdleUs));
    p.activity(kIdleUs + kS);
    CHECK(!p.resting());
    CHECK(!p.step(kIdleUs + 2 * kS, true, false, false, kIdleUs));
    CHECK(!p.step(2 * kIdleUs, true, false, false, kIdleUs));
    CHECK(p.step(2 * kIdleUs + kS, true, false, false, kIdleUs));
}

// Looks at noise never wake it, whatever its spread.
static void noiseSleeps() {
    rest::Sentinel s;
    s.reset();
    const int spread[] = {0, -40, 20, -60, 30, 10, -20, 50, -10, 40};   // about 6 dB peak to peak
    for (int i = 0; i < 4 * 3600; ++i)                                  // an hour of looks
        CHECK(!s.look(0, kNoise + spread[i % 10], kThreshold));
    CHECK(s.noise(0) > kNoise - 64 && s.noise(0) < kNoise + 64);
    CHECK(s.noise(1) == -1);   // never looked at
}

// A transmitter turned on: 20 dB over the noise wakes it at the second look.
static void transmitterWakes() {
    rest::Sentinel s;
    s.reset();
    for (int i = 0; i < 20; ++i) CHECK(!s.look(2, kNoise, kThreshold));
    CHECK(!s.look(2, kNoise + 320, kThreshold));
    CHECK(s.look(2, kNoise + 320, kThreshold));
    // One spike alone does not.
    rest::Sentinel t;
    t.reset();
    for (int i = 0; i < 20; ++i) CHECK(!t.look(2, kNoise, kThreshold));
    CHECK(!t.look(2, kNoise + 320, kThreshold));
    CHECK(!t.look(2, kNoise, kThreshold));
    CHECK(!t.look(2, kNoise + 320, kThreshold));
}

// A drone flying in from far away, its level rising 1 dB/s (16 per second, 4
// per look): it wakes the timer long before it reaches the pass threshold.
static void slowApproachWakes() {
    rest::Sentinel s;
    s.reset();
    for (int i = 0; i < 20; ++i) s.look(0, kNoise, kThreshold);
    int level = kNoise, looks = 0;
    bool woke = false;
    while (!woke && level < kThreshold) {
        level += 4;
        ++looks;
        woke = s.look(0, level, kThreshold);
    }
    CHECK(woke);
    CHECK(level < kNoise + 2 * rest::kWakeOverRssi);
    CHECK(looks < 4 * 15);   // under 15 s at 1 dB/s
}

// Near the pass threshold one look wakes it, even on the first look and with
// a noise reference that has crept up.
static void nearThresholdWakes() {
    rest::Sentinel s;
    s.reset();
    CHECK(s.look(5, kThreshold - rest::kNearThresholdRssi, kThreshold));
    CHECK(!s.look(6, kThreshold - rest::kNearThresholdRssi - 1, kThreshold));   // first look: the reference
    CHECK(s.look(6, kThreshold, kThreshold));
    // Out-of-range seats are ignored.
    CHECK(!s.look(-1, 1023, kThreshold) && !s.look(rest::kSeats, 1023, kThreshold));
}

// Each rest starts from scratch.
static void resetForgets() {
    rest::Sentinel s;
    s.reset();
    s.look(0, kNoise, kThreshold);
    s.look(0, kNoise + 320, kThreshold);
    s.reset();
    CHECK(s.noise(0) == -1);
    CHECK(!s.look(0, kNoise + 320, kThreshold));   // the new reference, not a second strong look
}

// Another rest time applies at once.
static void otherIdle() {
    rest::Policy p;
    CHECK(!p.step(59 * kS, true, false, false, 60 * kS));
    CHECK(p.step(60 * kS, true, false, false, 60 * kS));
    CHECK(!p.step(61 * kS, true, false, false, 2 * 60 * kS));   // made longer: awake again
    CHECK(p.step(120 * kS, true, false, false, 2 * 60 * kS));
}

// The settings' limits and defaults.
static void settings() {
    hw::SavingSettings s;
    CHECK(saving::valid(s) && s.rest && s.restMin == 15 && s.looksPerS == 4 && s.ethOff && s.gpsSleep);
    s.restMin = 0;
    CHECK(!saving::valid(s));
    s.restMin = 240;
    CHECK(saving::valid(s));
    s.restMin = 241;
    CHECK(!saving::valid(s));
    s.restMin = 1;
    s.looksPerS = 0;
    CHECK(!saving::valid(s));
    s.looksPerS = 9;
    CHECK(!saving::valid(s));
    s.looksPerS = 8;
    CHECK(saving::valid(s));
}

// At the fastest looks the noise creeps up fastest: a drone flying in at
// 1 dB/s still wakes the timer within 15 s.
static void fastLooksApproach() {
    rest::Sentinel s;
    s.reset();
    for (int i = 0; i < 20; ++i) s.look(0, kNoise, kThreshold);
    int level = kNoise, looks = 0;
    bool woke = false;
    while (!woke && level < kThreshold) {
        level += 2;   // 16 a second at 8 looks a second
        ++looks;
        woke = s.look(0, level, kThreshold);
    }
    CHECK(woke && looks < saving::kMaxLooks * 15);
}

// An hour resting with no base station: deep sleep; six more: off.
static void deeper() {
    using rest::Depth;
    rest::Deeper d;
    CHECK(d.step(0, false, true) == Depth::Awake);
    CHECK(d.step(kIdleUs, true, false) == Depth::Rest);
    const int64_t first = kIdleUs + rest::kDeepUs;   // counted from the start of the rest
    CHECK(d.step(first - 1, true, false) == Depth::Rest);
    CHECK(d.step(first, true, false) == Depth::Deep);
    // The base station back: rest again, and the hour starts over.
    CHECK(d.step(first + kS, true, true) == Depth::Rest);
    CHECK(d.step(first + rest::kDeepUs, true, false) == Depth::Rest);
    const int64_t deep = first + rest::kDeepUs + kS;
    CHECK(d.step(deep, true, false) == Depth::Deep);
    CHECK(d.step(deep + rest::kOffUs - 1, true, false) == Depth::Deep);
    CHECK(d.step(deep + rest::kOffUs, true, false) == Depth::Off);
    CHECK(d.step(deep + rest::kOffUs + kS, true, true) == Depth::Off);   // off stays off

    // Awake (a command, outside power) in deep sleep: the hour at rest and
    // then the six hours start over.
    rest::Deeper e;
    CHECK(e.step(0, true, false) == Depth::Rest);
    CHECK(e.step(rest::kDeepUs, true, false) == Depth::Deep);
    CHECK(e.step(rest::kDeepUs + 5 * 3600 * kS, false, false) == Depth::Awake);
    const int64_t again = rest::kDeepUs + 5 * 3600 * kS + kS;
    CHECK(e.step(again, true, false) == Depth::Rest);
    CHECK(e.step(again + rest::kDeepUs, true, false) == Depth::Deep);
    CHECK(e.step(again + rest::kDeepUs + rest::kOffUs - 1, true, false) == Depth::Deep);
    CHECK(e.step(again + rest::kDeepUs + rest::kOffUs, true, false) == Depth::Off);

    // A base station that keeps polling: never deeper than rest.
    rest::Deeper f;
    for (int64_t t = 0; t < 24 * 3600 * kS; t += 2 * kS) CHECK(f.step(t, true, true) == Depth::Rest);
    CHECK(!strcmp(rest::depthName(Depth::Deep), "deep sleep"));
}

int main() {
    deeper();
    otherIdle();
    settings();
    fastLooksApproach();
    whenToRest();
    activityWakes();
    noiseSleeps();
    transmitterWakes();
    slowApproachWakes();
    nearThresholdWakes();
    resetForgets();
    printf("rest: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
