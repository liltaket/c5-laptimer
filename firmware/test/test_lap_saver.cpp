// When the laps go to flash (src/lap_saver.h), on the passes that the link
// keeps (gate::Station has them in the timer; here a list).
#include "lap_saver.h"

#include <stdio.h>

#include <algorithm>
#include <map>

#include "fake_lap_flash.h"
#include "lap_json.h"
#include "laprf_usb.h"

using namespace laps;
using May = Quiet::May;

static int checks = 0, fails = 0;
#define CHECK(c) (++checks, (c) ? (void)0 : (++fails, (void)printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c)))

struct Timer : Source {
    static constexpr unsigned kKept = 256;
    struct Lap { uint32_t start, end; };
    uint16_t start = 11;
    std::map<uint16_t, Record> held;
    uint16_t next = 1;
    std::vector<Lap> rounds;   // end 0: it runs
    int64_t utcAtStart = 0;    // 0: not known
    uint8_t source = 3;
    uint32_t ms = 0;

    void fly(uint8_t seat = 1) {
        held[next] = passRecord(start, next, seat, ms, 900, 5658);
        held.erase((uint16_t)(next - kKept));
        ++next;
    }
    uint16_t nextPass() override { return next; }
    bool pass(uint16_t number, Record* out) override {
        if (!held.count(number)) return false;
        *out = held[number];
        return true;
    }
    Record round(Kind k, uint32_t at) {
        Record r;
        r.kind = k, r.start = start, r.ms = at;
        return r;
    }
    bool roundAfter(const uint32_t* afterMs, Record* out) override {
        for (const Lap& l : rounds)
            if (!afterMs || l.start > *afterMs) return *out = round(Kind::RoundStart, l.start), true;
        return false;
    }
    bool roundEnd(uint32_t startMs, Record* out) override {
        for (const Lap& l : rounds)
            if (l.start == startMs && l.end) return *out = round(Kind::RoundEnd, l.end), true;
        return false;
    }
    bool borrowed = false;
    bool lent() override { return borrowed; }
    bool date(Record* out) override { return utcAtStart && dateRecord(start, ms, utcAtStart + ms, source, out); }
};

static void run(Saver& s, Timer& t, uint32_t ms, May may = May::No) {
    for (; ms; ms -= 100) t.ms += 100, s.tick(t.ms, t, may);
}

static std::vector<Record> all(Store& s) {
    std::vector<Record> v;
    Record r;
    for (Place at = 0; s.before(&at, &r) > 0;) v.push_back(r);
    std::reverse(v.begin(), v.end());
    return v;
}
static unsigned count(const std::vector<Record>& v, Kind k) {
    return (unsigned)std::count_if(v.begin(), v.end(), [&](const Record& r) { return r.kind == k; });
}

// Each pass is there within a tick, one write a tick.
static void atOnce() {
    FakeFlash f(32);
    Saver s;
    CHECK(s.begin(f, 4711) && f.erases == kAhead && !s.taken(11));
    s.started(11);
    Timer t;
    run(s, t, 1000);
    CHECK(!s.saved().waiting && s.saved().works && f.writes == kAhead);   // the blocks' headers
    for (int i = 0; i < 6; ++i) t.fly((uint8_t)i);   // six at once, as Auto hands over
    for (unsigned i = 1; i <= 6; ++i) {
        const unsigned before = f.writes;
        run(s, t, 100);
        CHECK(f.writes == before + 1 && s.saved().waiting == 6 - i && s.saved().passes == i);
    }
    run(s, t, 5000);
    CHECK(f.writes == kAhead + 6 && f.erases == kAhead);
    Saver again;
    CHECK(again.begin(f, 4711) && again.taken(11) && !again.taken(12) && again.saved().passes == 6 && f.erases == kAhead + 1);   // eight ahead again
    again.started(12);
    Timer u;   // the next start counts from 1 again
    u.start = 12;
    u.fly();
    run(again, u, 100);
    const auto v = all(again.store());
    CHECK(v.size() == 7 && v[6].start == 12 && v[6].number == 1 && v[5].number == 6 && v[5].low == 5);
}

// The board's task ticks it as soon as it is there. Until the start has its
// number, which another task looks for in the same flash, nothing is touched.
static void beforeTheNumber() {
    FakeFlash f(32);
    Timer t;
    Saver s;
    CHECK(s.begin(f, 9));
    s.started(11);
    t.fly();
    run(s, t, 1000);
    s.askClear(s.store().newest());
    run(s, t, 100);   // the power goes while they are overwritten
    Saver again;
    CHECK(again.begin(f, 9) && again.store().clearing());
    t.start = 12, t.held.clear(), t.next = 1, t.borrowed = true;
    const unsigned writes = f.writes, erases = f.erases, reads = f.reads;
    run(again, t, 5000, May::Yes);
    CHECK(f.writes == writes && f.erases == erases && f.reads == reads);
    CHECK(!again.taken(12));
    again.started(12);
    run(again, t, 5000);
    const auto v = all(again.store());
    CHECK(!again.store().clearing() && !v.empty() && v.back().kind == Kind::LoanStart && v.back().start == 12);
}

// Longer than there is room for, without a pause: nothing is erased, it says
// what waits and what is lost, and saves all it still can in the first pause.
static void outOfRoom() {
    FakeFlash f(32);
    Saver s;
    s.begin(f, 4711);
    s.started(11);
    Timer t;
    const unsigned room = kAhead * kPerBlock;
    for (unsigned i = 0; i < room; ++i) t.fly(), run(s, t, 1000);
    CHECK(s.saved().passes == room && !s.saved().full && !s.saved().waiting && f.erases == kAhead);
    for (unsigned i = 0; i < 300; ++i) t.fly(), run(s, t, 1000);
    CHECK(f.erases == kAhead && s.saved().full && s.saved().waiting == Timer::kKept && s.saved().lost == 300 - Timer::kKept && s.saved().passes == room);
    run(s, t, 60000, May::Yes);
    CHECK(!s.saved().full && !s.saved().waiting && s.saved().lost == 44 && s.saved().passes == room + 256);
    const auto v = all(s.store());
    CHECK(v.back().number == room + 300 && v[room].number == room + 45 && v[room - 1].number == room);
    CHECK(f.erases == 2 * kAhead + 2);   // eight ahead again, no more: two were begun
}

static void pace() {
    FakeFlash f(32);
    Saver s;
    s.begin(f, 4711);
    s.started(11);
    Timer t;
    for (unsigned i = 0; i < 5 * kPerBlock; ++i) t.fly(), run(s, t, 100);
    const unsigned from = f.erases;
    run(s, t, 60000, May::No);
    CHECK(f.erases == from);
    run(s, t, 25000, May::Slowly);
    CHECK(f.erases == from + 3);
    t.fly();   // it comes first
    run(s, t, 100, May::Yes);
    CHECK(f.erases == from + 3 && !s.saved().waiting);
    run(s, t, 30000, May::Yes);
    CHECK(f.erases == from + 6);   // eight ahead again
}

static void rounds() {
    FakeFlash f(32);
    Saver s;
    s.begin(f, 4711);
    s.started(11);
    Timer t;
    run(s, t, 5000);
    t.rounds.push_back({5000, 0});
    t.fly();
    run(s, t, 1000);
    CHECK(count(all(s.store()), Kind::RoundStart) == 1 && count(all(s.store()), Kind::RoundEnd) == 0);
    t.rounds.back().end = 5900;
    t.rounds.push_back({6100, 0});
    run(s, t, 1000);
    t.rounds.back().end = 6800;
    run(s, t, 1000);
    const auto v = all(s.store());
    CHECK(v.size() == 5 && v[0].kind == Kind::Pass && v[1].ms == 5000 && v[2].kind == Kind::RoundEnd && v[2].ms == 5900 && v[3].ms == 6100 && v[4].ms == 6800);
    // The next start has its own.
    Saver again;
    again.begin(f, 4711);
    again.started(12);
    Timer u;
    u.start = 12;
    u.rounds.push_back({3000, 0});
    run(again, u, 1000);
    CHECK(count(all(again.store()), Kind::RoundStart) == 3 && all(again.store()).back().start == 12);
}

// Once when it is known, and again when it is another or from a better source:
// the last of a start counts.
static void dates() {
    FakeFlash f(32);
    Saver s;
    s.begin(f, 4711);
    s.started(11);
    Timer t;
    run(s, t, 90000);
    CHECK(all(s.store()).empty());
    t.utcAtStart = 1798012345678;
    run(s, t, 600000);
    CHECK(count(all(s.store()), Kind::Date) == 1 && utcOf(all(s.store())[0]) - all(s.store())[0].ms <= t.utcAtStart &&
          utcOf(all(s.store())[0]) - all(s.store())[0].ms > t.utcAtStart - 1000);
    t.utcAtStart += 1500;
    run(s, t, 600000);
    CHECK(count(all(s.store()), Kind::Date) == 1);
    t.utcAtStart += 1500;
    run(s, t, 600000);
    CHECK(count(all(s.store()), Kind::Date) == 2);
    t.source = 2, t.utcAtStart += 60000;   // the GPS lost its lock, and somebody else says another time
    run(s, t, 600000);
    CHECK(count(all(s.store()), Kind::Date) == 2);
    // Again among many passes, the same date, though nobody tells the time any more.
    const Record was = all(s.store()).back();
    t.utcAtStart = 0;
    for (unsigned i = 0; i < 200; ++i) t.fly(), run(s, t, 30000);
    const auto many = all(s.store());
    CHECK(count(many, Kind::Date) == 5 && many.size() == 205);
    for (size_t i = 0, last = 1; i < many.size(); ++i) {
        CHECK(i - last <= 70 || i < last);
        if (many[i].kind == Kind::Date && i > 1) CHECK(many[i].more == was.more && !apart(many[i], was) && many[i].ms > was.ms), last = i;
    }
    Timer u;   // a page's time first, then the GPS's
    u.start = 12, u.source = 1, u.utcAtStart = 1798012345678;
    s.started(12);
    Saver again;
    again.begin(f, 4711);
    again.started(12);
    run(again, u, 120000);
    u.source = 3;
    run(again, u, 120000);
    const auto v = all(again.store());
    const size_t n = v.size();
    CHECK(count(v, Kind::Date) == 7 && v[n - 2].more == 1 && v[n - 1].more == 3 && v[n - 1].start == 12);
}

// A loan's two ends, each start by itself.
static void loans() {
    FakeFlash f(32);
    Saver s;
    s.begin(f, 4711);
    s.started(11);
    Timer t;
    run(s, t, 5000);
    CHECK(all(s.store()).empty());
    for (int i = 0; i < 5; ++i) t.fly();
    t.borrowed = true;
    run(s, t, 1000);
    t.fly();
    run(s, t, 1000);
    t.borrowed = false;
    run(s, t, 1000);
    const auto v = all(s.store());
    CHECK(v.size() == 8 && v[5] == loanRecord(11, 5100, true) && v[7] == loanRecord(11, 7100, false));   // since when, not once it was its turn
    t.borrowed = true;
    run(s, t, 1000);
    Saver again;   // it goes on over a start
    again.begin(f, 4711);
    again.started(12);
    Timer u;
    u.start = 12, u.borrowed = true;
    run(again, u, 1000);
    CHECK(all(again.store()).back() == loanRecord(12, 100, true) && count(all(again.store()), Kind::LoanStart) == 3);
}

// Cleared: asked for at any time, also while somebody flies, done when it
// says so, and the laps that come after have their date.
static void clears() {
    FakeFlash f(32);
    Saver s;
    s.begin(f, 4711);
    s.started(11);
    Timer t;
    t.utcAtStart = 1798012345678;
    for (int i = 0; i < 700; ++i) t.fly(), run(s, t, 1000);
    CHECK(s.saved().area == s.store().area() && s.saved().newest == s.store().newest() && s.saved().newest);
    const Place seen = s.saved().newest;
    t.fly();   // after whoever clears looked: it stays
    run(s, t, 100);
    s.askClear(seen);
    s.askClear(seen - 100);
    CHECK(s.saved().clearing && s.saved().passes == 701);
    run(s, t, 100);
    CHECK(s.saved().passes == 1 && s.saved().clearing);
    const unsigned erases = f.erases;
    run(s, t, 1000);
    t.fly();   // a pass goes before the rest of it
    run(s, t, 100);
    CHECK(s.saved().passes == 2 && s.saved().clearing);
    run(s, t, 60000);
    CHECK(!s.saved().clearing && s.saved().passes == 2 && f.erases == erases && count(all(s.store()), Kind::Date) == 1);
    // With no room for the word of it, it waits, and still says so.
    while (s.store().room()) t.fly(), run(s, t, 100);
    s.askClear(s.saved().newest);
    run(s, t, 60000);
    CHECK(s.saved().clearing && s.saved().passes > 0);
    run(s, t, 90000, May::Yes);
    CHECK(!s.saved().clearing && s.saved().passes == 0);
    // Flash that does not take it: laps are saved all the same.
    for (int i = 0; i < 40; ++i) t.fly(), run(s, t, 100);
    const uint32_t from = (uint32_t)(s.saved().newest / 256 % 32 * kBlock), before = s.saved().failures;
    f.stuckAt = from + (s.saved().newest % 256 - 20 + 1) * 16 + 4;
    s.askClear(s.saved().newest);
    for (int i = 0; i < 40; ++i) t.fly(), run(s, t, 1000);
    CHECK(s.saved().clearing && s.saved().passes == 40 && s.saved().failures > before && s.saved().failures <= before + 5);
    f.stuckAt = ~0u;
    run(s, t, 15000);
    CHECK(!s.saved().clearing && s.saved().passes == 40);
}

static void faults() {
    FakeFlash dead(32);
    dead.readFails = true;
    Saver s;
    CHECK(!s.begin(dead, 4711) && !s.saved().works && !s.taken(11));
    Timer t;
    t.fly();
    run(s, t, 5000, May::Yes);
    CHECK(!s.saved().works && !dead.writes && !dead.erases);
    FakeFlash f(32);
    Saver u;
    u.begin(f, 4711);
    u.started(11);
    f.refuse = 1000000;
    const unsigned before = f.writes;
    run(u, t, 60000);
    CHECK(f.writes - before <= 21 && u.saved().waiting == 1 && u.saved().failures == f.writes - before);
    f.refuse = 0;
    run(u, t, 10000);
    CHECK(!u.saved().waiting && u.saved().passes == 1);
}

static void quiet() {
    Quiet q;
    uint32_t ms = 5000;
    unsigned heard = 130, floor = 130;   // seat 3; the others hear noise, 8 dB
    auto go = [&](uint32_t forMs, bool busy = false, bool resting = false) {
        for (; forMs; forMs -= 100) {
            ms += 100;
            for (unsigned seat = 0; seat < 8; ++seat) q.reading(seat, (uint16_t)(seat == 3 ? heard : 130)), q.floor(seat, (uint16_t)(seat == 3 ? floor : 130));
            q.step(ms, busy, resting);
        }
    };
    go(kQuietMs);
    CHECK(q.may() == May::No);
    go(200);
    CHECK(q.may() == May::Yes);
    go(100, true);
    CHECK(q.may() == May::No);
    go(100, false, true);
    CHECK(q.may() == May::Yes);   // it rests
    go(100, true, true);
    CHECK(q.may() == May::No);    // something is held back
    // A drone that waits at the start: the floor rises to it in time.
    heard = 700;
    for (int i = 0; i < 5000; ++i) floor = 130 + i / 10, go(100);
    CHECK(q.may() == May::No);
    heard = 130 + 95;
    go(1900);
    CHECK(q.may() == May::No);
    go(200);
    CHECK(q.may() == May::Yes);   // gone for two seconds
    // Beside Wi-Fi: only after the long wait, and slowly.
    heard = 700;
    go(100, true);
    go(kLongQuietMs - 100);
    CHECK(q.may() == May::No);
    go(200);
    CHECK(q.may() == May::Slowly);
    go(100, true);
    CHECK(q.may() == May::No);
    // Tuned while its drone is on: the drone is all the floor there has been.
    heard = floor = 130;
    go(kQuietMs + 100);
    CHECK(q.may() == May::Yes);
    q.tuned(3);
    heard = floor = 700;
    go(kQuietMs + 10000);
    CHECK(q.may() == May::No);
    // The drone off again. A tuning starts the wait again.
    heard = floor = 130;
    go(3000);
    CHECK(q.may() == May::Yes);
    q.tuned(3);
    go(kQuietMs);
    CHECK(q.may() == May::No);
    go(200);
    CHECK(q.may() == May::Yes);
    // A gain that lifts the noise: the long wait only.
    q.tuned(3);
    heard = floor = 300;
    go(kLongQuietMs);
    CHECK(q.may() == May::No);
    go(200);
    CHECK(q.may() == May::Slowly);
}

static void json() {
    char out[lapjson::kPartCap];
    auto is = [&](size_t n, const char* want) { return n == strlen(want) && !strcmp(out, want); };
    CHECK(is(lapjson::record(300, passRecord(77, 5, 6, 12345, 900, 5917), out, sizeof out), "{\"at\":300,\"boot\":77,\"n\":5,\"seat\":6,\"ms\":12345,\"peak\":900,\"mhz\":5917}"));
    CHECK(is(lapjson::record(300, passRecord(77, 5, 6, 12345, 4092 | laprf::kDoubt, 5917), out, sizeof out),
             "{\"at\":300,\"boot\":77,\"n\":5,\"seat\":6,\"ms\":12345,\"peak\":4092,\"mhz\":5917,\"doubt\":1}"));
    racelogic::Round round;
    round.n = 3, round.final = true, round.endBy = racelogic::EndBy::Time, round.laps = 50, round.mins = 30, round.holeshot = true;
    round.minLapDs = 600, round.startMs = 1000, round.endMs = 2000;
    const Record begin = roundRecord(77, round, false);
    racelogic::Round back = roundOf(begin);
    CHECK(back.n == 3 && back.final && back.endBy == round.endBy && back.laps == 50 && back.mins == 30 && back.holeshot && back.minLapDs == 600 && back.startMs == 1000);
    CHECK(is(lapjson::record(301, begin, out, sizeof out), "{\"at\":301,\"boot\":77,\"round\":3,\"start\":1000,\"final\":true,\"end_by\":\"mins\",\"laps\":50,\"mins\":30,\"holeshot\":true,\"min_lap_ms\":60000}"));
    CHECK(is(lapjson::record(302, roundRecord(77, round, true), out, sizeof out), "{\"at\":302,\"boot\":77,\"round\":3,\"end\":2000}"));
    Record date;
    CHECK(dateRecord(77, 5000, 1798012345000, 3, &date));
    CHECK(is(lapjson::record(303, date, out, sizeof out), "{\"at\":303,\"boot\":77,\"utc\":1798012345000,\"ms\":5000,\"from\":\"gps\"}"));
    CHECK(is(lapjson::saved(Saved(), out, sizeof out), "{\"works\":false,\"laps\":0,\"all\":false,\"waiting\":0,\"lost\":0,\"full\":false,\"clearing\":false,\"failures\":0,\"area\":0,\"newest\":0}"));
    // The longest there can be.
    Record r = begin;
    r.start = r.number = r.value = 0xFFFF, r.ms = 0xFFFFFFFF, r.more = r.low = 0;
    for (Kind k : {Kind::Pass, Kind::RoundStart, Kind::RoundEnd, Kind::Date, Kind::Cleared, Kind::LoanStart, Kind::LoanEnd}) r.kind = k, CHECK(lapjson::record(0xFFFFFFFF, r, out, sizeof out));
    Saved s;
    s.passes = 65535, s.waiting = 256, s.lost = s.failures = s.newest = 0xFFFFFFFF, s.area = 0xFFFF;
    CHECK(lapjson::saved(s, out, sizeof out) && !lapjson::saved(s, out, 40) && !*out);
}

int main() {
    json();
    atOnce();
    beforeTheNumber();
    outOfRoom();
    pace();
    rounds();
    dates();
    loans();
    clears();
    faults();
    quiet();
    printf("test_lap_saver: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
