// The copy of a timer's saved laps (common/lap_copy.h) against the timer's
// own store, page by page as the link carries them.
#include "lap_copy.h"

#include <stdio.h>

#include <algorithm>
#include <memory>
#include <random>
#include <set>

#include "../../firmware/src/mode_json.h"
#include "../../firmware/src/mode_saver.h"
#include "../../firmware/test/fake_lap_flash.h"

using namespace laps;
using base::LapCopy;

static int checks = 0, fails = 0;
#define CHECK(c) (++checks, (c) ? (void)0 : (++fails, (void)printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c)))

static std::mt19937 rnd(9);

struct Timer {
    FakeFlash flash;
    Store store;
    uint32_t n = 0;
    uint16_t start = 1;
    uint32_t id = 0;   // not paired
    explicit Timer(uint32_t area, unsigned blocks = 32) : flash(blocks) { store.begin(flash, area); }
    void fly(unsigned laps) {
        while (laps--) {
            if (!store.room()) CHECK(store.eraseOne());
            ++n;
            CHECK(store.write(passRecord(start, (uint16_t)n, n % 8, n * 1000, 900, 5658)) == Store::Wrote::Yes);
        }
    }
    void clear(Place to) {
        if (!store.room()) store.eraseOne();
        CHECK(store.clear(to, start) == Store::Wrote::Yes);
    }
    gate::SavedPage page(Place before) {
        gate::SavedPage p;
        p.before = before;
        p.area = store.area();
        p.count = (uint8_t)store.run(before, p.records, gate::kSavedPerReply, &p.first);
        return p;
    }
    std::vector<LapCopy::Lap> all() {
        std::vector<LapCopy::Lap> v;
        LapCopy::Lap l;
        for (l.at = 0; store.before(&l.at, &l.r) > 0;) v.push_back(l);
        return v;
    }
};

static uint32_t ms = 1;
// One reading from the newest down: how many pages, and whether it came to its end.
static bool fetch(LapCopy& c, Timer& t, unsigned most = 100000, unsigned* pages = nullptr) {
    for (LapCopy::Next next = {true, 0}; next.ask; next = c.add(t.page(next.before), t.id)) {
        if (!most--) return false;
        if (pages) ++*pages;
        c.tick(ms += 2000, true);
    }
    return true;
}
static void settle(LapCopy& c) {
    for (int i = 0; i < 1000 && c.forgetting(); ++i) c.tick(ms += 100, false);
    CHECK(!c.forgetting());
}
static std::vector<LapCopy::Lap> held(LapCopy& c, uint16_t area) {
    std::vector<LapCopy::Lap> v;
    LapCopy::Lap l[40];
    for (Place before = 0;;) {
        const int n = c.read(area, before, l, 40);
        CHECK(n >= 0);
        if (n < 0) return v;
        v.insert(v.end(), l, l + n);
        if (n < 40) return v;
        before = l[n - 1].at;
    }
}
// What is held is the timer's own, and the newest without a hole: how many of
// those, before the first hole it admits to.
static size_t same(LapCopy& c, Timer& t) {
    const uint16_t area = t.store.area();
    const auto a = held(c, area), b = t.all();
    size_t k = 0, whole = 0;
    bool ok = true, joined = true;
    unsigned passes = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        passes += a[i].r.kind == Kind::Pass;
        joined = joined && (!i || c.joined(area, a[i - 1].at, a[i].at));
        while (k < b.size() && b[k].at > a[i].at) ++k;
        if (k == b.size()) continue;   // the timer has it no longer
        ok &= a[i].at == b[k].at && a[i].r == b[k].r;
        if (!joined) continue;
        ok &= k == i;
        ++whole;
    }
    CHECK(ok && (a.empty() || !joined || c.whole(area) || c.newest(area) >= a[0].at));
    CHECK(c.laps(area) == passes);
    return whole;
}

static void copies() {
    Timer t(5);
    FakeFlash f(8);
    LapCopy c;
    CHECK(!c.works() && !c.add(t.page(0), t.id).ask);
    CHECK(c.begin(f, 1) && c.works() && c.whole(6) && !c.newest(6));
    CHECK(!c.add(t.page(0), t.id).ask && c.whole(6));   // the timer has none
    c.tick(ms += 1000, false);
    CHECK(!f.erases && !f.writes);
    t.fly(603);
    CHECK(c.add(t.page(0), t.id).ask && !c.laps(6));   // no room before an erase
    unsigned pages = 0;
    CHECK(fetch(c, t, 100000, &pages) && pages <= 603 / 4 + 5 && same(c, t) == 603 && c.whole(6));
    const unsigned writes = f.writes;
    pages = 0;
    CHECK(fetch(c, t, 100000, &pages) && pages == 1 && f.writes == writes);   // nothing new: one question
    t.fly(10);
    pages = 0;
    CHECK(fetch(c, t, 100000, &pages) && pages == 3 && same(c, t) == 613 && f.writes == writes + 11);
    LapCopy again;
    CHECK(again.begin(f, 2) && same(again, t) == 613 && again.whole(6) && again.newest(6) == t.store.newest());
    // Cut off on the way: what is missing between is read next, and then the rest.
    t.fly(300);
    CHECK(!fetch(again, t, 30) && !again.whole(6));
    LapCopy third;
    CHECK(third.begin(f, 2) && !third.whole(6));
    pages = 0;
    CHECK(fetch(third, t, 100000, &pages) && pages <= 50 && same(third, t) == 913 && third.whole(6));
}

// More than there is room for: the newest are here, it says that not all
// are, and it does not go round and round.
static void more() {
    Timer t(5);
    FakeFlash f(8);
    LapCopy c;
    c.begin(f, 1);
    t.fly(7000);
    CHECK(fetch(c, t) && !c.whole(6));
    const size_t n = same(c, t);
    CHECK(n > 1500 && n < 1785 && f.erases <= 9);
    unsigned pages = 0;
    for (int i = 0; i < 20; ++i) CHECK(fetch(c, t, 100000, &pages));
    CHECK(pages <= 40);
    size_t least = n;
    const unsigned before = f.erases;
    for (int i = 0; i < 1000; ++i) {   // a few at a time, for a season
        t.fly(1 + rnd() % 30);
        CHECK(fetch(c, t));
        if (i % 20 == 0) least = std::min(least, same(c, t));
    }
    CHECK(least > 1000);
    CHECK(f.erases - before < 500);   // some 15,000 records are 61 blocks
    printf("  copy of a full timer: %zu at first, never under %zu, %u erases for 1000 sittings\n", n, least, f.erases - before);
}

static bool there(const FakeFlash& f, uint32_t n) {
    const uint32_t lapMs = n * 1000;
    for (size_t i = 0; i + 16 <= f.bytes.size(); i += 16)
        if (!memcmp(&f.bytes[i + 4], &lapMs, 4) && f.bytes[i + 10] >> 4 == 1) return true;
    return false;
}

static void clears() {
    Timer t(5);
    FakeFlash f(8);
    LapCopy c;
    c.begin(f, 1);
    t.fly(500);
    CHECK(fetch(c, t));
    const Place seen = t.store.newest();
    t.fly(50);   // flown since the page was looked at
    CHECK(fetch(c, t));
    t.clear(seen);
    CHECK(fetch(c, t) && c.forgotten(6) == seen && c.forgetting() && c.laps(6) == 50 && same(c, t) == 51 && c.whole(6));
    CHECK(there(f, 1) && there(f, 500));
    LapCopy again;   // a start on the way
    for (int i = 0; i < 5; ++i) c.tick(ms += 100, false);
    CHECK(again.begin(f, 1) && again.forgetting() && same(again, t) == 51 && again.whole(6));
    settle(again);
    for (uint32_t n = 1; n <= 500; ++n) CHECK(!there(f, n));
    CHECK(there(f, 501) && there(f, 550) && same(again, t) == 51 && again.whole(6));
    LapCopy third;
    CHECK(third.begin(f, 1) && !third.forgetting() && same(third, t) == 51);
    // All: also what this base station never saw of it.
    t.fly(100);
    t.clear(t.store.newest());
    CHECK(fetch(third, t) && !third.laps(6) && third.whole(6));
    settle(third);
    CHECK(!there(f, 550));
}

// Two timers in turn: each has its newest here.
static void two() {
    Timer a(5), b(77);
    FakeFlash f(8);
    LapCopy c;
    c.begin(f, 1);
    a.fly(3000), b.fly(3000);
    CHECK(fetch(c, a) && fetch(c, b) && fetch(c, a) && fetch(c, b));
    for (int i = 0; i < 300; ++i) {
        a.fly(rnd() % 40), b.fly(rnd() % 40);
        CHECK(fetch(c, a) && fetch(c, b));
    }
    const unsigned before = f.erases;
    unsigned pages = 0;
    for (int i = 0; i < 100; ++i) CHECK(fetch(c, a, 100000, &pages) && fetch(c, b, 100000, &pages));
    CHECK(f.erases - before <= 8);   // it settles
    CHECK(same(c, a) > 400 && same(c, b) > 400);
    printf("  two timers: %u and %u laps, %u erases in 100 rounds without a lap\n", c.laps(6), c.laps(78), f.erases - before);
}

// Anything at any time: a power loss, a flash that fails, a page that is cut
// off. What it gives is always the timer's own, and at rest without a hole.
static void anything() {
    for (int turn = 0; turn < 40; ++turn) {
        Timer t(rnd());
        const uint16_t area = t.store.area();
        t.id = turn % 3 ? 0xABC : 0;
        FakeFlash f(8, turn % 2 ? 0xFF : 0x5A);
        auto c = std::make_unique<LapCopy>();
        CHECK(c->begin(f, rnd()));
        for (int i = 0; i < 60; ++i) {
            t.fly(rnd() % 120);
            if (rnd() % 12 == 0 && t.store.newest()) t.clear(t.store.newest() - rnd() % 200);
            if (rnd() % 4 == 0) f.cutAfter = (long)(rnd() % 6000);
            if (rnd() % 9 == 0) f.refuse = rnd() % 5;
            if (rnd() % 9 == 0) f.readsLeft = rnd() % 3000;
            if (rnd() % 9 == 0) t.start++;
            try {
                fetch(*c, t, rnd() % 200);
                for (unsigned k = rnd() % 30; k--;) c->tick(ms += 100, false);
            } catch (PowerCut&) {}
            f.readsLeft = ~0u;
            for (unsigned k = 0; k < 30 && !c->works(); ++k) c->tick(ms += 1000, false);
            CHECK(c->works());
            if (f.cutAfter >= 0 || rnd() % 5 == 0) {
                f.cutAfter = -1;
                c = std::make_unique<LapCopy>();
                CHECK(c->begin(f, rnd()));
            }
            const auto a = t.all(), h = held(*c, area);
            size_t k = 0;
            bool ok = true;
            for (const auto& l : h) {
                while (k < a.size() && a[k].at > l.at) ++k;
                if (k < a.size()) ok &= a[k].at == l.at && a[k].r == l.r;   // else gone from the timer
            }
            CHECK(ok);
        }
        f.refuse = 0;
        for (int i = 0; i < 40; ++i) fetch(*c, t), c->tick(ms += 20000, true);
        CHECK(same(*c, t) >= std::min<size_t>(t.all().size(), 1000));
        CHECK(c->areaOf(0xABC, 0) == (t.id ? area : 0));
        settle(*c);
        CHECK(!f.outside);
    }
}

static void broken() {
    Timer t(5);
    t.fly(50);
    FakeFlash f(8);
    f.readFails = true;
    LapCopy c;
    CHECK(!c.begin(f, 1) && !c.works() && !c.add(t.page(0), t.id).ask);
    f.readFails = false;
    f.eraseFails = true;
    CHECK(c.begin(f, 1));
    CHECK(!fetch(c, t, 50) && !c.laps(6) && c.failures());   // it waits for room, and has nothing
    f.eraseFails = false;
    c.tick(ms += 20000, true);
    CHECK(fetch(c, t) && same(c, t) == 50);
}

// The small copy of the power modes: one record at a time for months, the timer
// with more than there is room for. How much of the newest is always here.
static void small() {
    Timer t(5, 14);
    FakeFlash f(4);
    LapCopy c;
    CHECK(c.begin(f, 1));
    t.fly(2500);
    CHECK(fetch(c, t));
    const size_t first = same(c, t);
    const unsigned erases = f.erases;
    size_t least = first;
    unsigned pages = 0;
    for (unsigned i = 0; i < 6000; ++i) {
        t.fly(1);
        CHECK(fetch(c, t, 100, &pages));
        least = std::min(least, i % 41 ? least : same(c, t));
    }
    printf("  the small copy: %zu at first, never under %zu, %u erases and %u pages for 6000 more\n", first, least, f.erases - erases, pages);
    CHECK(least >= 250 && f.erases - erases <= 60 && pages <= 2 * 6000);
}

// The power modes of a timer that was on for days: the copy's part of them has
// its dates too, also when the page told the time once.
static void dated(uint32_t changeMs, uint32_t forMs) {
    struct Page : Clock {
        Record told;
        bool date(Record* out) override { return *out = told, true; }
    } page;
    FakeFlash timer(14), f(4);
    modes::Kept kept = {};
    modes::Saver s;
    modes::Now now;
    LapCopy c;
    CHECK(s.begin(timer, 5, &kept) && c.begin(f, 1) && dateRecord(3, 60000, 1798000000000, 1, &page.told));
    s.started(3, modes::Why::PowerLost);
    now.battery.mv = 3800;
    for (uint32_t t = 0; t < forMs; t += 1000) {
        now.mode = t / changeMs % 2 ? modes::Mode::Rest : modes::Mode::Awake;
        s.tick(t, now, page, Quiet::May::Yes);
        if (t % 600000) continue;
        for (LapCopy::Next next = {true, 0}; next.ask; c.tick(ms += 2000, true)) {
            gate::SavedPage p;
            p.before = next.before, p.area = s.store().area();
            p.count = (uint8_t)s.store().run(p.before, p.records, gate::kSavedPerReply, &p.first);
            next = c.add(p, 7);
        }
    }
    struct Copy : modejson::Log {
        LapCopy& c;
        uint16_t area;
        Copy(LapCopy& copy, uint16_t a) : c(copy), area(a) {}
        int read(Place before, Placed* out, unsigned n) override { return c.read(area, before, out, n); }
        bool joined(Place a, Place b) override { return c.joined(area, a, b); }
        bool all(void (*fn)(void*, Place, const Record&), void* me) override { return c.all(area, fn, me); }
    } copy(c, s.store().area());
    unsigned items = 0;
    for (long before = 0; before >= 0;) {
        struct To : modejson::Out {
            std::string s;
            void add(const char* text) override { s += text; }
        } to;
        CHECK(modejson::answer(&copy, modejson::Head(), before, to));
        CHECK(to.s.find("\"utc\":null") == std::string::npos);
        // A hole only far down: what came first goes first, and that can be newer than what is below it.
        CHECK(to.s.find("\"gap\"") == std::string::npos || items >= 200);
        const bool more = to.s.find("\"more\":true") != std::string::npos;
        const long was = before;
        before = -1;
        for (size_t at = 0; (at = to.s.find("{\"at\":", at)) != std::string::npos; ++at, ++items)
            if (more) before = atol(to.s.c_str() + at + 6);
        CHECK(before != was);
    }
    printf("  the modes of %.1f days in one start: %u of them in the small copy\n", forMs / 86400000.0, items);
    CHECK(items >= 200);
}

// The timers paired with this base station.
struct Paired : LapCopy::Timers {
    std::vector<uint32_t> ids;
    bool known = true;
    int pairedIds(uint32_t (&id)[kMost]) override {
        std::copy(ids.begin(), ids.end(), id);
        return known ? (int)ids.size() : -1;
    }
};

// Whose laps they are, by the timer's id: also after a start, and as long as
// any of them is there.
static void whose() {
    Timer a(5), b(77);
    a.id = 0xA, b.id = 0xB;
    FakeFlash f(8);
    LapCopy c;
    c.begin(f, 1);
    a.fly(100);
    CHECK(fetch(c, a) && c.areaOf(0xA, 0) == 6 && !c.areaOf(0xB, 0) && !c.areaOf(0, 0));
    CHECK(c.areaOf(0xB, 78) == 78 && !c.areaOf(0xB, 6));   // what it says, but never another's
    for (int i = 0; i < 400; ++i) {   // through the ring some times over
        a.fly(rnd() % 40), b.fly(i < 200 ? rnd() % 40 : 0);
        CHECK(fetch(c, a) && (i >= 200 || fetch(c, b)));
        LapCopy again;
        CHECK(again.begin(f, 1));
        CHECK(again.areaOf(0xA, 0) == 6 && again.areaOf(0xB, 0) == c.areaOf(0xB, 0) && (!again.laps(78) || again.areaOf(0xB, 0) == 78));
    }
    CHECK(!c.laps(78) && !c.areaOf(0xB, 0));   // the last of its laps has gone, and so has its name
    // It has begun anew: the new ones are its own, the old ones are there too.
    Timer anew(99);
    anew.id = 0xA;
    anew.fly(3);
    CHECK(fetch(c, anew) && c.areaOf(0xA, 0) == 100 && c.areaOf(0xA, 6) == 6 && c.laps(6) && same(c, anew) == 3);
}

// A copy from before it said whose they are: all of it is there still, and
// nobody's until the timer says that it is its own.
static void older() {
    Timer a(5);
    a.fly(700);
    FakeFlash f(8);
    LapCopy c;
    c.begin(f, 1);
    CHECK(fetch(c, a));   // without an id nothing is written that was not before
    for (size_t i = 0; i + 16 <= f.bytes.size(); i += 16) CHECK(f.bytes[i + 10] >> 4 != (int)Kind::Owner || f.bytes[i] == 0xFF || !(i % kBlock));
    LapCopy now;
    CHECK(now.begin(f, 1) && now.laps(6) == 700 && !now.areaOf(0xA, 0));
    a.id = 0xA;
    const unsigned writes = f.writes;
    CHECK(fetch(now, a) && now.areaOf(0xA, 0) == 6 && same(now, a) == 700 && f.writes == writes + 1);
    LapCopy again;
    CHECK(again.begin(f, 1) && again.areaOf(0xA, 0) == 6 && same(again, a) == 700 && fetch(again, a) && f.writes == writes + 1);
}

// More areas than there are places for.
static void full() {
    FakeFlash f(8);
    LapCopy c;
    Paired paired;
    std::vector<std::unique_ptr<Timer>> t;
    const auto add = [&](uint32_t id) {
        t.push_back(std::make_unique<Timer>(10 * (uint32_t)t.size() + 9));
        t.back()->id = id;
        t.back()->fly(20);
        return t.back()->store.area();
    };
    const auto start = [&] { CHECK(c.begin(f, 1, &paired)); };
    start();
    for (uint32_t i = 0; i < 12; ++i) {
        const uint16_t area = add(i + 1);
        CHECK(fetch(c, *t[i]) && c.laps(area) == 20 && !c.full().area);
    }
    paired.ids = {1, 2, 3, 5, 6, 7, 8, 99};
    // The one before is read again, but that is no lap: the fourth stays the longest without one.
    CHECK(fetch(c, *t[3]));
    const uint16_t gone = t[3]->store.area(), area = add(99);
    CHECK(fetch(c, *t.back()) && c.laps(area) == 20 && !c.laps(gone) && !c.areaOf(4, 0) && held(c, gone).empty());
    LapCopy::Full told = c.full();
    CHECK(told.area == area && told.gone == gone && told.timer == 4 && !c.full().area);
    start();
    CHECK(c.laps(area) == 20 && !c.laps(gone) && !c.areaOf(4, 0) && held(c, gone).empty());
    for (unsigned i = 0; i < 12; ++i) CHECK(i == 3 || same(c, *t[i]) == 20);
    // It comes back: another goes, and it is whole again, over a start too.
    t[3]->fly(5);
    CHECK(fetch(c, *t[3]) && same(c, *t[3]) == 25 && c.full().timer == 9);
    start();
    CHECK(same(c, *t[3]) == 25 && c.areaOf(4, 0) == gone && !c.areaOf(9, 0));
    // Those of a timer that is paired never go, an older one of it neither.
    paired.ids = {1, 2, 3, 4, 5, 6, 7, 8};
    for (uint32_t id : {1u, 2u, 3u, 8u}) add(id), CHECK(fetch(c, *t.back()) && c.full().gone);
    const uint16_t none = add(50);
    const unsigned writes = f.writes;
    CHECK(c.add(t.back()->page(0), 50).full && !c.laps(none) && c.full().area == none && !c.full().gone);
    CHECK(c.add(t.back()->page(0), 50).full && !c.full().area && f.writes == writes);   // said once
    paired.known = false;   // not known which: none goes
    CHECK(c.add(t.back()->page(0), 50).full && f.writes == writes);
    paired.known = true;
    paired.ids.pop_back();
    CHECK(fetch(c, *t.back()) && c.laps(none) == 20 && c.full().timer == 8);
}

// Areas from before it was known whose they are: one of them may be a paired
// timer's that has not said so yet.
static void fullOfOlder() {
    FakeFlash f(8);
    LapCopy c;
    Paired paired;
    std::vector<std::unique_ptr<Timer>> t;
    CHECK(c.begin(f, 1, &paired));
    for (uint32_t i = 0; i < 12; ++i) {
        t.push_back(std::make_unique<Timer>(10 * i + 9));
        t[i]->fly(10);
        CHECK(fetch(c, *t[i]));
    }
    Timer x(500);
    x.id = 77, x.fly(10);
    paired.ids = {1, 77};
    CHECK(c.add(x.page(0), x.id).full && c.full().area == 501);
    t[0]->id = 1;   // it answers, and the first one is its own
    CHECK(fetch(c, *t[0]) && fetch(c, x) && same(c, x) == 10 && same(c, *t[0]) == 10);
    const LapCopy::Full told = c.full();
    CHECK(told.gone == t[1]->store.area() && !told.timer);
}

// Two timers whose areas have the same number, one in sixteen thousand: never
// one's laps among the other's.
static void sameNumber() {
    Timer a(5), b(5);
    a.id = 0xA, b.id = 0xB;
    FakeFlash f(8);
    LapCopy c;
    Paired paired;
    paired.ids = {0xA, 0xB};
    CHECK(c.begin(f, 1, &paired));
    a.fly(30), b.fly(500);
    CHECK(fetch(c, a) && c.add(b.page(0), b.id).full && same(c, a) == 30 && !c.areaOf(0xB, 6));
    paired.ids = {0xB};
    CHECK(fetch(c, b) && same(c, b) == 500 && !c.areaOf(0xA, 0));
    CHECK(c.begin(f, 1, &paired) && same(c, b) == 500 && c.areaOf(0xB, 0) == 6);
}

// Not read is not "nothing": neither the page's question, nor the timer's
// page, nor what is found after a clear.
static void unread() {
    Timer t(5);
    t.id = 7;
    FakeFlash f(8);
    LapCopy c;
    c.begin(f, 1);
    t.fly(600);
    CHECK(fetch(c, t));
    LapCopy::Lap l[40];
    f.readFails = true;
    CHECK(c.read(6, 0, l, 40) == -1 && !c.all(6, [](void*, Place, const Record&) {}, nullptr));
    f.readFails = false;
    CHECK(c.read(6, 0, l, 40) == 40);
    for (unsigned good = 0; good < 70; ++good) {   // in the middle of it
        f.readsLeft = good;
        const int n = c.read(6, l[39].at, l, 40);
        f.readsLeft = ~0u;
        CHECK(n == -1 || n == 40);
        c.read(6, 0, l, 40);
    }
    // The clear is stored, and then it cannot be read what is left.
    t.clear(t.store.newest() - 100);
    const auto page = t.page(0);
    const auto bytes = f.bytes;
    unsigned lost = 0;
    for (unsigned good = 0; good < 600; good += 7) {
        f.bytes = bytes;
        CHECK(c.begin(f, 1));
        f.readsLeft = good;
        const LapCopy::Next next = c.add(page, t.id);
        CHECK(next.failed || c.laps(6) <= 100);
        if (!c.works()) ++lost, CHECK(next.failed && c.read(6, 0, l, 40) == -1);
        f.readsLeft = ~0u;
        for (int i = 0; i < 30 && next.failed; ++i) c.tick(ms += 1000, false);
        CHECK(c.works() && fetch(c, t) && same(c, t) == t.all().size());
    }
    CHECK(lost > 10);
}

// How much is read of the flash for one page of the list, the radio waiting.
static void quick() {
    Timer t(5), other(77);
    t.id = 7, other.id = 8;
    FakeFlash f(8);
    LapCopy c;
    c.begin(f, 1);
    for (int i = 0; i < 60; ++i) t.fly(100), other.fly(rnd() % 20), CHECK(fetch(c, t) && fetch(c, other));
    f.reads = 0;
    LapCopy::Lap l[40];
    unsigned pages = 0, most = 0;
    Place before = 0;
    CHECK(c.read(6, 0, l, 40) == 40);
    printf("  the first page: %u reads", f.reads);
    for (int n = 40; n == 40; ++pages) {
        f.reads = 0;
        n = c.read(6, before, l, 40);
        if (n > 0) before = l[n - 1].at;
        most = std::max(most, f.reads);
    }
    printf(", each of %u after it at most %u\n", pages, most);
    CHECK(pages > 20 && most <= 96);
}

int main() {
    whose();
    older();
    full();
    fullOfOlder();
    sameNumber();
    unread();
    quick();
    dated(2 * 3600000, 8 * 86400000);
    for (unsigned gap = 60000; gap < 200000; gap += 20000) dated(gap + 10000, 86400000);
    small();
    copies();
    more();
    clears();
    two();
    broken();
    anything();
    printf("test_lap_copy: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
