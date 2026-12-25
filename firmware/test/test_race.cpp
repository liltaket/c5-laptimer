// The timer's own race session: rounds, laps, their end and auto-start
// (src/race_logic.h), and its JSON and format form (src/race_json.cpp).
#include <stdio.h>
#include <string.h>

#include <initializer_list>

#include "race_json.h"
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
    // The end is the latest finish, not the last one reported: a slow, wide
    // pass is over, and reported, after a quicker one that finished later.
    CHECK(s.round(0).endMs == 65000);
    s.start(80000, 0);
    s.step(80000, 0, false);
    s.pass(0, 80500);
    s.pass(1, 80600);
    s.step(140000, 0, false);
    s.pass(1, 141200);
    CHECK(s.pass(0, 141000) == racelogic::kEnded && s.round(1).endMs == 141200);
    s.clear();

    // One who never comes round again: the grace ends it.
    s.start(100000, 0);
    s.step(100000, 0, false);
    s.pass(0, 100100);
    s.pass(1, 100200);
    s.step(160000, 0, false);
    s.pass(0, 161000);
    CHECK(s.step(160000 + racelogic::kGraceMs - 1, 0, false) == racelogic::kNone);
    CHECK(s.step(160000 + racelogic::kGraceMs, 0, false) == racelogic::kEnded);
    CHECK(s.roundCount() == 1);
}

// A pilot whose passes are held back (detect.h, Auto) is not in the round yet,
// and it waits for them; not for ever, and not once they came to nothing.
static void heldBack() {
    for (bool pass : {true, false}) {
        Session s;
        s.setFormat(laps(1));
        s.start(0, 0);
        s.step(0, 0, false);
        CHECK(s.hold(2) == racelogic::kNone && s.state() == State::Running);   // nobody in it
        s.pass(0, 1000);
        CHECK(s.pass(0, 11000) == racelogic::kNone && s.state() == State::Running);
        if (pass) {
            s.pass(1, 3000);
            CHECK(s.hold(0) == racelogic::kNone);   // in it now
            CHECK(s.pass(1, 14000) == racelogic::kEnded && s.round(0).endMs == 14000 && s.laps(1) == 1);
        } else {
            CHECK(s.hold(4) == racelogic::kNone);
            CHECK(s.hold(0) == racelogic::kEnded && s.round(0).endMs == 11000 && s.state() == State::Idle);
            CHECK(s.hold(2) == racelogic::kNone && s.hold(0) == racelogic::kNone);   // no round
        }
    }
    Session s;
    s.setFormat(laps(1));
    s.start(0, 0);
    s.step(0, 0, false);
    s.hold(2);
    s.pass(0, 1000);
    s.pass(0, 11000);
    // The format's limit, and the time that a pass from before it can take to come.
    CHECK(s.step(120000 + racelogic::kHeldMs - 1, 0, false) == racelogic::kNone);
    CHECK(s.step(120000 + racelogic::kHeldMs, 0, false) == racelogic::kEnded && s.round(0).endMs == 120000);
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

    // Another race starts during a round: the round ends there, with its
    // laps and without the end's signal; a staged one is called off.
    f.laps = 3;
    s.setFormat(f);
    s.start(291000, 0);
    s.step(291000, 0, false);
    s.pass(0, 297000);
    CHECK(s.state() == State::Running && s.laps(0) == 1);
    CHECK(s.step(298000, 0, true) == racelogic::kNone && s.state() == State::Idle);
    CHECK(s.current()->endMs == 298000 && s.laps(0) == 1 && s.nextMs() == 0);
    const unsigned kept = s.roundCount();
    s.start(298500, 1000);
    CHECK(s.step(299500, 0, true) == racelogic::kNone && s.state() == State::Idle && s.roundCount() == kept);
    f.laps = 1;
    s.setFormat(f);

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
    // A stop that names its round spares another one staged, running or finishing.
    Session r;
    Format f = laps(1, false);
    f.autoS = 10;
    r.setFormat(f);
    CHECK(!r.anotherRound(0) && !r.anotherRound(5000));   // no round
    r.start(1000, 4000);
    CHECK(!r.anotherRound(5000) && r.anotherRound(4999));
    r.step(5000, 0, false);
    CHECK(r.state() == State::Running && !r.anotherRound(5000) && r.anotherRound(0));
    r.pass(0, 15000);
    for (uint32_t t = 15000; r.state() != State::Waiting && t < 200000; t += 100) r.step(t, 0, false);
    CHECK(r.state() == State::Waiting && !r.anotherRound(5000) && !r.anotherRound(1));   // a countdown is stopped by any
    for (uint32_t t = r.nextMs(); r.state() == State::Waiting; t += 100) r.step(t, 0, false);
    CHECK(r.anotherRound(5000) && !r.anotherRound(r.current()->startMs));

    uint8_t id = s.id();
    CHECK(s.clear() && s.roundCount() == 0 && s.id() == (uint8_t)(id + 1));
    s.start(0, 0);
    CHECK(s.current()->n == 1);
    CHECK(!s.clear());   // not while one runs
}

// The JSON the page reads, and cmd=format's fields.
static void json() {
    char out[racejson::kPartCap];
    Format f;
    CHECK(racejson::format(f, out, sizeof out) > 0);
    CHECK(!strcmp(out, "{\"end_by\":\"laps\",\"laps\":3,\"mins\":2,\"holeshot\":true,\"auto\":0,"
                       "\"delay_min\":2,\"delay_max\":5,\"min_lap_ms\":3000,\"rank\":\"laps\"}"));
    CHECK(racejson::format(f, out, 20) == 0);   // never cut short

    racelogic::Round r;
    r.n = 7;
    r.final = true;
    r.laps = 4;
    r.mins = 2;
    r.minLapDs = 25;
    r.startMs = 123456;
    CHECK(racejson::round(r, out, sizeof out) > 0);
    CHECK(!strcmp(out, "{\"n\":7,\"final\":true,\"end_by\":\"laps\",\"laps\":4,\"mins\":2,\"holeshot\":false,"
                       "\"min_lap_ms\":2500,\"start\":123456,\"end_ms\":null}"));
    r.endMs = 200000;
    racejson::round(r, out, sizeof out);
    CHECK(strstr(out, "\"end_ms\":200000}"));

    CHECK(racejson::state(3, State::Waiting, 5000, out, sizeof out) > 0);
    CHECK(!strcmp(out, "\"session\":3,\"state\":\"waiting\",\"next\":5000"));
    racejson::state(4, State::Finishing, 0, out, sizeof out);
    CHECK(!strcmp(out, "\"session\":4,\"state\":\"finishing\",\"next\":null"));

    // What is left out stays; anything out of range changes nothing.
    CHECK(!racejson::fromForm("cmd=format&end_by=mins&mins=5&auto=120&rank=best3c&min_lap_ms=4040", f));
    CHECK(f.endBy == EndBy::Time && f.mins == 5 && f.autoS == 120 && f.rank == racelogic::Rank::Best3Consecutive &&
          f.minLapDs == 40 && f.laps == 3 && f.holeshot);
    Format before = f;
    CHECK(racejson::fromForm("cmd=format&laps=51", f) && f == before);
    CHECK(racejson::fromForm("cmd=format&auto=5", f) && f == before);
    CHECK(racejson::fromForm("cmd=format&delay_min=9&delay_max=3", f) && f == before);
    CHECK(racejson::fromForm("cmd=format&end_by=fast", f) && f == before);
    CHECK(racejson::fromForm("cmd=format&rank=worst", f) && f == before);
    CHECK(racejson::fromForm("cmd=format&holeshot=2", f) && f == before);
    CHECK(racejson::fromForm("cmd=format&laps=3x", f) && f == before);   // not a number
    CHECK(racejson::fromForm("cmd=format&laps=0000000000000005&mins=7", f) && f == before);
    CHECK(racejson::fromForm("cmd=format&rank=the best of three&mins=7", f) && f == before);
    uint32_t left;
    CHECK(racejson::startBy("cmd=start&by=00000000000001000", 500, &left));
    CHECK(!racejson::fromForm("cmd=format&holeshot=0&laps=10", f) && !f.holeshot && f.laps == 10);
}

// The last moment for a start, on the timer's clock.
static void startBy() {
    uint32_t left = 0;
    auto why = [&](const char* form, uint32_t now) { return racejson::startBy(form, now, &left); };
    auto is = [&](const char* form, uint32_t now, const char* text) {
        const char* w = why(form, now);
        return w && !strcmp(w, text);
    };
    CHECK(!why("cmd=start&delay=3000", 5000) && left == racejson::kNoLimit);   // an older page
    CHECK(!why("cmd=start&by=13000", 5000) && left == 8000);
    CHECK(!why("cmd=start&by=13000&delay=0", 13000) && left == 0);
    CHECK(is("cmd=start&by=13000", 13001, racejson::kTooLate));
    CHECK(is("cmd=start&by=13000", 40000000, racejson::kTooLate));
    // The clock wraps after 49.7 days, and passes 2^31 halfway there.
    CHECK(!why("cmd=start&by=4000", 4294963296u) && left == 8000);
    CHECK(is("cmd=start&by=4294967295", 10, racejson::kTooLate));
    CHECK(!why("cmd=start&by=2147487648", 2147479648u) && left == 8000);
    // The timer restarted: its clock is far behind the one it was meant for.
    CHECK(is("cmd=start&by=3600000", 4000, racejson::kOtherClock));
    CHECK(!why("cmd=start&by=30000", 0) && is("cmd=start&by=30001", 0, racejson::kOtherClock));
    const char* const kBad[] = {"by=", "by=-1", "by=1e4", "by=5000.5", "by=4294967296", "by=99999999999999"};
    for (const char* bad : kBad)
        CHECK(why(bad, 5000) && !is(bad, 5000, racejson::kTooLate) && left == racejson::kNoLimit);

    // The round a stop is for; what cannot be read names none.
    uint32_t start = 7;
    CHECK(!racejson::stopStart("cmd=stop", &start));
    CHECK(racejson::stopStart("cmd=stop&start=4294967295", &start) && start == 4294967295u);
    CHECK(racejson::stopStart("cmd=stop&start=0", &start) && start == 0);
    const char* const kNone[] = {"cmd=stop&start=", "cmd=stop&start=null", "cmd=stop&start=5000.5", "cmd=stop&start=4294967296"};
    for (const char* none : kNone) CHECK(!racejson::stopStart(none, &start));
}

int main() {
    json();
    startBy();
    formats();
    lapsRound();
    noHoleshot();
    lapsLimit();
    timedRound();
    heldBack();
    autoStart();
    stopAndKeep();
    printf("test_race: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
