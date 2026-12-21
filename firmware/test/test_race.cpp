// The timer's own race session: rounds, laps, their end and auto-start
// (src/race_logic.h).
#include <stdio.h>

#include "race_logic.h"

using racelogic::EndBy;
using racelogic::Format;
using racelogic::Session;
using racelogic::State;

static int checks, fails;
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
        }                                                           \
    } while (0)

static Format laps(uint8_t n, bool holeshot = true) {
    Format f;
    f.endBy = EndBy::Laps;
    f.laps = n;
    f.holeshot = holeshot;
    f.minLapDs = 50;   // 5 s
    return f;
}

static void formats() {
    Format f;
    CHECK(racelogic::valid(f));
    f.laps = 0;
    CHECK(!racelogic::valid(f));
    f = Format{};
    f.autoS = 5;
    CHECK(!racelogic::valid(f));
    f.autoS = 120;
    CHECK(racelogic::valid(f));
    f.delayMinS = 6;   // above the latest
    CHECK(!racelogic::valid(f));
    f = Format{};
    f.mins = 31;
    CHECK(!racelogic::valid(f));
}

// A start is staged, then runs at its time; the holeshot starts the clock.
static void lapsRound() {
    Session s;
    CHECK(s.setFormat(laps(2)));
    CHECK(s.start(1000, 3000));
    CHECK(s.state() == State::Staging);
    CHECK(!s.setFormat(laps(3)));   // not while a round is staged
    CHECK(s.step(3999, 0, false) == racelogic::kNone);
    CHECK(s.step(4000, 0, false) == racelogic::kStarted);
    CHECK(s.state() == State::Running);
    CHECK(s.pass(0, 3990) == racelogic::kNone && !s.laps(0));   // before the start: false start, not counted
    s.pass(0, 4500);                     // holeshot
    s.pass(1, 4600);
    CHECK(s.laps(0) == 0);
    s.pass(0, 7000);                     // under the 5 s minimum lap
    CHECK(s.laps(0) == 0);
    s.pass(0, 14500);
    s.pass(1, 15000);
    CHECK(s.laps(0) == 1 && s.laps(1) == 1);
    CHECK(s.pass(0, 24000) == racelogic::kNone);   // seat 0 done, seat 1 still flying
    CHECK(s.laps(0) == 2);
    s.pass(0, 34000);                    // done: no more laps
    CHECK(s.laps(0) == 2);
    CHECK(s.pass(1, 26000) == racelogic::kEnded);
    CHECK(s.state() == State::Idle);
    CHECK(s.roundCount() == 1 && s.round(0).n == 1 && s.round(0).startMs == 4000 && s.round(0).endMs == 26000);
    CHECK(s.round(0).laps == 2 && s.round(0).holeshot && !s.round(0).final);
}

// Without a holeshot the first lap runs from the start.
static void noHoleshot() {
    Session s;
    s.setFormat(laps(1, false));
    s.start(0, 0);
    CHECK(s.step(0, 0, false) == racelogic::kStarted);
    CHECK(s.pass(0, 2000) == racelogic::kNone && !s.laps(0));   // sooner than the minimum lap after the start
    CHECK(s.pass(0, 9000) == racelogic::kEnded && s.laps(0) == 1);
}

// A laps round that not everyone finishes ends at its time limit.
static void lapsLimit() {
    Session s;
    Format f = laps(5);
    f.mins = 1;
    s.setFormat(f);
    s.start(0, 0);
    s.step(0, 0, false);
    s.pass(2, 1000);
    CHECK(s.step(59999, 0, false) == racelogic::kNone);
    CHECK(s.step(60000, 0, false) == racelogic::kEnded);
    CHECK(s.round(0).endMs == 60000);
}

// A timed round: after the time each pilot's next pass is their last; the
// round ends once all have, or after the grace.
static void timedRound() {
    Session s;
    Format f = laps(1);
    f.endBy = EndBy::Time;
    f.mins = 1;
    s.setFormat(f);
    s.start(0, 0);
    s.step(0, 0, false);
    s.pass(0, 500);
    s.pass(1, 600);
    s.pass(0, 20000);
    s.pass(0, 40000);
    s.pass(1, 30000);
    CHECK(s.laps(0) == 2 && s.laps(1) == 1);
    CHECK(s.step(60000, 0, false) == racelogic::kNone && s.state() == State::Finishing);
    CHECK(s.pass(0, 61000) == racelogic::kNone && s.laps(0) == 3);
    s.pass(0, 70000);   // done
    CHECK(s.laps(0) == 3);
    CHECK(s.pass(1, 65000) == racelogic::kEnded && s.laps(1) == 2);
    CHECK(s.round(0).endMs == 65000);

    // One who never comes round again: the grace ends it.
    s.start(100000, 0);
    s.step(100000, 0, false);
    s.pass(0, 100100);
    s.pass(1, 100200);
    s.step(160000, 0, false);
    s.pass(0, 161000);
    CHECK(s.step(160000 + racelogic::kGraceMs - 1, 0, false) == racelogic::kNone);
    CHECK(s.step(160000 + racelogic::kGraceMs, 0, false) == racelogic::kEnded);
    CHECK(s.roundCount() == 2 && s.round(1).n == 2);
}

// Auto-start stages the next round after the pause, with a delay in the
// format's range; a stop, a LapRF race or a final ends it.
static void autoStart() {
    Session s;
    Format f = laps(1, false);
    f.autoS = 60;
    f.delayMinS = 2;
    f.delayMaxS = 5;
    s.setFormat(f);
    s.start(0, 0);
    s.step(0, 0, false);
    CHECK(s.pass(0, 10000) == racelogic::kEnded);
    CHECK(s.state() == State::Waiting && s.nextMs() == 70000);
    CHECK(s.step(69999, 0, false) == racelogic::kNone);
    CHECK(s.step(70000, 1234, false) == racelogic::kStaged);
    CHECK(s.state() == State::Staging && s.current()->n == 2 && s.current()->startMs == 70000 + 2000 + 1234);
    s.step(73234, 0, false);
    s.pass(0, 80000);
    CHECK(s.state() == State::Waiting);

    // Turning auto-start off while waiting.
    f.autoS = 0;
    CHECK(s.setFormat(f) && s.state() == State::Idle);
    f.autoS = 60;
    s.setFormat(f);

    // A stop while waiting.
    s.start(100000, 0);
    s.step(100000, 0, false);
    s.pass(0, 110000);
    CHECK(s.state() == State::Waiting);
    s.stop(111000);
    CHECK(s.state() == State::Idle && s.roundCount() == 3);

    // Another race when it is due.
    s.start(200000, 0);
    s.step(200000, 0, false);
    s.pass(0, 210000);
    CHECK(s.step(270000, 0, true) == racelogic::kNone && s.state() == State::Idle);

    // A final is first to its own laps, and no round follows it.
    CHECK(!s.start(300000, 0, true, 0));
    CHECK(s.start(300000, 0, true, 2));
    s.step(300000, 0, false);
    CHECK(s.current()->final && s.current()->laps == 2);
    s.pass(3, 310000);
    CHECK(s.pass(3, 320000) == racelogic::kEnded && s.state() == State::Idle);
}

// A stop calls off a staged round; the session keeps its last kRounds rounds.
static void stopAndKeep() {
    Session s;
    s.setFormat(laps(1, false));
    s.start(0, 5000);
    s.stop(1000);
    CHECK(s.roundCount() == 0 && s.state() == State::Idle);
    s.start(2000, 0);
    CHECK(s.current()->n == 1);
    s.step(2000, 0, false);
    s.stop(3000);   // a running round ends now
    CHECK(s.round(0).endMs == 3000);
    for (unsigned i = 0; i < racelogic::kRounds + 3; ++i) {
        s.start(10000 + i * 1000, 0);
        s.step(10000 + i * 1000, 0, false);
        s.stop(10500 + i * 1000);
    }
    CHECK(s.roundCount() == racelogic::kRounds);
    CHECK(s.round(0).n == 5 && s.current()->n == racelogic::kRounds + 4);
    CHECK(s.clear() && s.roundCount() == 0);
    s.start(0, 0);
    CHECK(s.current()->n == 1);
    CHECK(!s.clear());   // not while one runs
}

int main() {
    formats();
    lapsRound();
    noHoleshot();
    lapsLimit();
    timedRound();
    autoStart();
    stopAndKeep();
    printf("test_race: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
