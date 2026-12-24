// Splits and speeds on a course (common/splits.cpp): which pass counts, what
// is waited for, corrections, the limits of what is told, and that laps stay
// when their passes have fallen out.
#include <stdio.h>
#include <string.h>

#include <initializer_list>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "splits.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define SAME(a, b) do { ++checks; const std::string x_ = (a), y_ = (b); if (x_ != y_) { ++fails; printf("FAIL %s:%d: \"%s\", expected \"%s\"\n", __FILE__, __LINE__, x_.c_str(), y_.c_str()); } } while (0)

using namespace course;

constexpr uint32_t kLap = 0x11, kA = 0x22, kB = 0x33;

struct Page : Rules {
    std::vector<Part> parts = {{0, 0, false, 4000, 60000}};   // by fromMs
    std::vector<uint32_t> outs;
    Part at(uint32_t ms) const override {
        Part p = parts[0];
        for (const Part& q : parts)
            if ((int32_t)(ms - q.fromMs) >= 0) p = q;
        return p;
    }
    bool out(const Pass& p) const override {
        for (uint32_t id : outs)
            if (id == p.id) return true;
        return false;
    }
};

struct Room : Memory {
    int held = 0;
    bool full = false;
    void* take(size_t n) override { return full ? nullptr : (++held, malloc(n)); }
    void give(void* p) override { --held, free(p); }
};

struct Track {
    Page page;
    Room room;
    std::unique_ptr<Splits> s = std::make_unique<Splits>(page, room);
    std::map<uint32_t, uint32_t> ids;   // by timer
    explicit Track(unsigned others = 1, uint32_t dm0 = 0, uint32_t dm1 = 0) {
        Course c;
        c.n = 1 + others;
        const uint32_t id[] = {kLap, kA, kB};
        for (unsigned i = 0; i < c.n; ++i) c.timers[i].id = id[i];
        c.timers[0].dm = dm0, c.timers[1].dm = dm1;
        CHECK(c.valid());
        s->set(c);
    }
    uint32_t pass(uint32_t timer, uint32_t ms, unsigned seat = 0, uint16_t mhz = 5658, uint16_t off = 0) {
        Pass p;
        p.timer = timer, p.id = ++ids[timer], p.ms = ms, p.seat = (uint8_t)seat, p.mhz = mhz, p.offCm = off;
        s->passed(p);
        return p.id;
    }
    void again(uint32_t timer, uint32_t id, uint32_t ms, uint16_t off = 0) {
        Pass p;
        p.timer = timer, p.id = id, p.ms = ms, p.mhz = 5658, p.offCm = off;
        s->passed(p);
    }
    void heard(uint32_t ms) { s->heard(kLap, ms), s->heard(kA, ms), s->heard(kB, ms); }
    // Each lap by its start: "start-end leg leg", a leg its ms, "~" after one
    // that is not sure, or why there is none.
    std::string laps(unsigned seat = 0) {
        static const char* const kWhy[] = {"ok", "flying", "waiting", "none", "several", "order", "start", "unknown"};
        s->work();
        std::map<uint32_t, std::string> by;
        for (const Lap* l = s->after(0); l; l = s->after(l->n)) {
            if (l->gone || l->seat != seat) continue;
            std::string t = std::to_string(l->startMs) + "-" + (l->open ? "" : std::to_string(l->endMs));
            for (unsigned k = 0; k < s->course().n; ++k) {
                const Leg g = s->leg(*l, k);
                t += " " + (g.why == Why::Ok ? std::to_string(g.ms) + (g.sure ? "" : "~") : std::string(kWhy[(int)g.why]));
            }
            by[l->startMs] = t;
        }
        std::string all;
        for (auto& [ms, t] : by) all += (all.empty() ? "" : "|") + t;
        return all;
    }
    const Lap* lap(uint32_t startMs, unsigned seat = 0) {
        s->work();
        for (const Lap* l = s->after(0); l; l = s->after(l->n))
            if (l->startMs == startMs && l->seat == seat) return l;
        return nullptr;
    }
};

static void onePassCounts() {
    Track t;
    t.pass(kLap, 10000);
    SAME(t.laps(), "10000- flying flying");
    t.pass(kA, 14000);
    SAME(t.laps(), "10000- 4000 flying");   // at once
    t.pass(kLap, 30000);
    SAME(t.laps(), "10000-30000 4000 16000|30000- flying flying");
    // The next one without a pass: not before the timer has told all of it.
    t.pass(kLap, 50000);
    SAME(t.laps(), "10000-30000 4000 16000|30000-50000 waiting waiting|50000- flying flying");
    t.s->heard(kA, 49999);
    CHECK(t.laps().find("30000-50000 waiting waiting") != std::string::npos);
    t.s->heard(kA, 50000);
    CHECK(t.laps().find("30000-50000 none none") != std::string::npos);
    // Two: nobody can tell which.
    t.pass(kA, 54000), t.pass(kA, 56000);
    CHECK(t.laps().find("50000- several several") != std::string::npos);
    // What it heard first is not forgotten by an older word.
    t.s->heard(kA, 20000);
    CHECK(t.laps().find("30000-50000 none none") != std::string::npos);
}

// A pass at the same moment as a lap's end is in neither lap.
static void edges() {
    Track t;
    t.pass(kLap, 10000), t.pass(kA, 10000), t.pass(kA, 30000), t.pass(kLap, 30000), t.pass(kLap, 50000);
    t.heard(60000);
    SAME(t.laps(), "10000-30000 none none|30000-50000 none none|50000- flying flying");
}

static void corrections() {
    Track t;
    t.pass(kLap, 10000), t.pass(kLap, 40000);
    t.heard(40000);
    SAME(t.laps(), "10000-40000 none none|40000- flying flying");
    const uint32_t before = t.lap(10000)->n;
    const uint32_t id = t.pass(kA, 15000);   // held back by the timer, and told late
    SAME(t.laps(), "10000-40000 5000 25000|40000- flying flying");
    const uint32_t after = t.lap(10000)->n;
    CHECK(after > before);
    t.again(kA, id, 15000);   // the same again: nothing to tell
    t.s->work();
    CHECK(t.lap(10000)->n == after);
    t.again(kA, id, 15100);   // another time
    SAME(t.laps(), "10000-40000 5100 24900|40000- flying flying");

    // The lap timer's own come late: one lap is two, and the first keeps its start.
    t.pass(kLap, 25000);
    SAME(t.laps(), "10000-25000 5100 9900|25000-40000 none none|40000- flying flying");
    // And one that makes a later one too soon after it.
    Track u;
    u.pass(kLap, 10000), u.pass(kLap, 30000), u.pass(kLap, 50000);
    u.heard(50000);
    SAME(u.laps(), "10000-30000 none none|30000-50000 none none|50000- flying flying");
    u.pass(kLap, 29000);
    SAME(u.laps(), "10000-29000 none none|29000-50000 none none|50000- flying flying");
    CHECK(u.lap(30000) && u.lap(30000)->gone);
    // Taken out by hand, and put back.
    u.page.outs = {4}, u.s->rulesChanged();
    SAME(u.laps(), "10000-30000 none none|30000-50000 none none|50000- flying flying");
    CHECK(!u.lap(30000)->gone && u.lap(29000)->gone);
}

static void threeTimers() {
    Track t(2);
    t.pass(kLap, 10000), t.pass(kA, 15000), t.pass(kB, 22000), t.pass(kLap, 40000);
    t.pass(kA, 45000), t.pass(kLap, 70000);                       // no B
    t.pass(kB, 75000), t.pass(kA, 80000), t.pass(kLap, 100000);   // the wrong way round
    t.heard(100000);
    SAME(t.laps(), "10000-40000 5000 7000 18000|40000-70000 5000 none none|70000-100000 order order order|100000- flying flying flying");
}

static void lapRules() {
    Track t;
    // A pass too soon is none; one too late begins anew.
    t.pass(kLap, 10000), t.pass(kLap, 12000), t.pass(kA, 15000), t.pass(kLap, 30000), t.pass(kLap, 100000), t.pass(kLap, 120000);
    t.heard(120000);
    SAME(t.laps(), "10000-30000 5000 15000|100000-120000 none none|120000- flying flying");
    // Landed: no lap is being flown any more.
    t.heard(180001);
    SAME(t.laps(), "10000-30000 5000 15000|100000-120000 none none");

    // A round from the start signal, without a holeshot, and what follows it.
    Track r;
    r.page.parts.push_back({1, 50000, true, 3000, 0});
    r.page.parts.push_back({2, 150000, false, 4000, 60000});
    r.pass(kLap, 40000), r.pass(kLap, 51000), r.pass(kA, 60000), r.pass(kLap, 75000), r.pass(kA, 80000), r.pass(kLap, 145000), r.pass(kLap, 155000), r.pass(kLap, 175000);
    r.heard(180000);
    SAME(r.laps(), "50000-75000 start 15000|75000-145000 5000 65000|155000-175000 none none|175000- flying flying");
    CHECK(r.lap(50000)->signal && !r.lap(75000)->signal);
}

// Who it was is told by the channel: the other timer's seats are its own.
static void channels() {
    Track t;
    t.pass(kLap, 10000, 0, 5658), t.pass(kLap, 11000, 1, 5800);
    t.pass(kA, 14000, 5, 5658), t.pass(kA, 16000, 0, 5800);
    t.pass(kLap, 30000, 0, 5658), t.pass(kLap, 32000, 1, 5800);
    t.heard(32000);
    SAME(t.laps(0), "10000-30000 4000 16000|30000- flying flying");
    SAME(t.laps(1), "11000-32000 5000 16000|32000- flying flying");
    // A seat that changed channel between two passes: maybe another drone.
    t.pass(kLap, 50000, 0, 5700);
    t.heard(50000);
    SAME(t.laps(0), "10000-30000 4000 16000|50000- flying flying");
    // Told again by one that does not know the channel: it is known still, also
    // if the clocks are compared a little differently.
    Track u;
    u.pass(kLap, 10000);
    Pass p;
    p.timer = kA, p.id = u.pass(kA, 14000), p.ms = 14002;
    u.pass(kLap, 30000);
    u.s->passed(p);
    SAME(u.laps(), "10000-30000 4002 15998|30000- flying flying");
    // One that turned out to be on either of two is not.
    p.either = true;
    u.s->passed(p);
    u.heard(30000);
    CHECK(u.laps().find("10000-30000 unknown unknown") == 0);
}

// Whose a pass was is not known: nothing is said that it could change.
static void unknownChannels() {
    Track t;
    t.pass(kLap, 10000, 0, 5658), t.pass(kA, 14000, 0, 0);
    SAME(t.laps(), "10000- unknown unknown");
    t.pass(kA, 15000);
    const uint32_t from = t.pass(kLap, 30000, 0, 0);
    t.pass(kA, 33000);
    t.pass(kLap, 50000), t.pass(kA, 53000), t.pass(kA, 54000), t.pass(kA, 55000, 0, 0);
    t.heard(60000);
    SAME(t.laps(), "10000-30000 unknown unknown|30000-50000 unknown unknown|50000- several several");
    // Known later. Another drone's pass at the other timer then.
    t.again(kLap, from, 30000);
    Pass p;
    p.timer = kA, p.id = 1, p.ms = 14000, p.mhz = 5800;
    t.s->passed(p);
    SAME(t.laps(), "10000-30000 5000 15000|30000-50000 3000 17000|50000- several several");
    CHECK(t.lap(10000)->settled && t.lap(10000)->mhz == 5658);
}

static void speeds() {
    Track t(1, 1205);   // 120.5 m
    t.pass(kLap, 10000, 0, 5658, 300), t.pass(kA, 15000, 0, 5658, 400), t.pass(kLap, 30000);
    t.heard(30000);
    Leg g = t.s->leg(*t.lap(10000), 0);
    CHECK(g.speed && g.cmps == 2410 && g.speedSure && g.board && g.sure);
    CHECK(g.offCmps == 100);   // 5 m of 120.5
    CHECK(!t.s->leg(*t.lap(10000), 1).speed);   // no length
    // Another length counts for what is flown already, and a page can tell.
    Course c = t.s->course();
    c.timers[0].dm = 2410, c.timers[1].dm = 1500;
    const uint32_t n = t.s->changes(), starts = t.s->starts();
    t.s->set(c);
    CHECK(t.s->changes() != n && t.s->starts() == starts);
    CHECK(t.s->leg(*t.lap(10000), 0).cmps == 4820);
    // One of the two does not say how far off it is.
    g = t.s->leg(*t.lap(10000), 1);
    CHECK(g.speed && g.cmps == 1000 && !g.offCmps && g.sure && !g.speedSure && !g.board);
    // The same pass again, now with that.
    t.again(kLap, 2, 30000, 300);
    t.s->work();
    CHECK(t.s->leg(*t.lap(10000), 1).speedSure);

    // 5 m off: of 50 m a speed, of 100 m one that can be a best.
    struct { uint32_t dm; bool sure, board; } cases[] = {{499, false, false}, {500, true, false}, {999, true, false}, {1000, true, true}};
    for (auto& k : cases) {
        Track u(1, k.dm);
        u.pass(kLap, 10000, 0, 5658, 300), u.pass(kA, 13000, 0, 5658, 400);
        g = u.s->leg(*u.lap(10000), 0);
        CHECK(g.speed && g.sure && g.speedSure == k.sure && g.board == k.board);
    }
    // Faster than anybody flies. With a length two seconds are no limit, without it they are.
    Track u(1, 1000);
    u.pass(kLap, 10000, 0, 5658, 100), u.pass(kA, 11428, 0, 5658, 100), u.pass(kLap, 13427);
    u.pass(kLap, 30000, 0, 5658, 100), u.pass(kA, 31429, 0, 5658, 100), u.pass(kLap, 33429);
    CHECK(u.lap(30000) != nullptr);
    g = u.s->leg(*u.lap(10000), 0);
    CHECK(g.cmps == 7003 && !g.sure && !g.speedSure && !g.board);
    g = u.s->leg(*u.lap(30000), 0);
    CHECK(g.cmps == 6998 && g.sure && g.speedSure);
    Track v;
    v.pass(kLap, 10000), v.pass(kA, 11999), v.pass(kLap, 30000), v.pass(kA, 32000), v.pass(kLap, 50000);
    CHECK(!v.s->leg(*v.lap(10000), 0).sure && v.s->leg(*v.lap(30000), 0).sure);
}

static void bests() {
    Track t(1, 1000);
    auto all = [](void*, const Lap&) { return true; };
    auto seat1 = [](void*, const Lap& l) { return l.seat == 1; };
    uint32_t ms = 10000;
    // A lap with this long to the other timer, of a drone that is off by so much at each.
    auto fly = [&](uint32_t leg, uint16_t off = 176, unsigned seat = 0) {
        t.pass(kLap, ms, seat, (uint16_t)(5658 + seat), off), t.pass(kA, ms + leg, seat, (uint16_t)(5658 + seat), off);
        t.pass(kLap, ms + 20000, seat, (uint16_t)(5658 + seat), off);
        return (ms += 100000) - 100000;
    };
    auto best = [&](unsigned stretch = 0) { return t.s->work(), t.s->best(stretch, all, nullptr); };
    const uint32_t first = fly(5000);
    CHECK(!best().have);   // the other timer may yet tell of a second pass
    t.heard(ms);
    Best b = best();
    CHECK(b.have && b.ms == 5000 && b.msStart == first && b.haveSpeed && b.cmps == 2000 && b.cmpsStart == first);
    b = best(1);
    CHECK(b.have && b.ms == 15000 && !b.haveSpeed);
    const uint32_t second = fly(4600);   // within 10 % of the next
    t.heard(ms);
    b = best();
    CHECK(b.ms == 4600 && b.cmps == 2174 && b.cmpsStart == second);
    // Far over all others: not before there is another like it.
    const uint32_t far = fly(3000);
    t.heard(ms);
    b = best();
    CHECK(b.ms == 3000 && b.msStart == far && b.cmps == 2174 && b.cmpsStart == second);
    fly(3200);
    t.heard(ms);
    b = best();
    CHECK(b.cmps == 3333 && b.cmpsStart == far);
    // As fast again: the first one keeps it. Not sure enough, or not known: no best speed.
    fly(3000), fly(2900, 400), fly(2800, 0);
    t.heard(ms);
    b = best();
    CHECK(b.cmps == 3333 && b.cmpsStart == far);
    // Two passes there, and too fast to be true.
    fly(2950), t.pass(kA, ms - 100000 + 9000), fly(1000);
    t.heard(ms);
    b = best();
    CHECK(b.ms == 2800 && b.cmps == 3333);
    const uint32_t other = fly(6000, 176, 1);
    t.heard(ms);
    b = (t.s->work(), t.s->best(0, seat1, nullptr));
    CHECK(b.have && b.ms == 6000 && b.msStart == other && b.cmps == 1667);
    // A late pass takes it back.
    t.pass(kA, far + 7000);
    b = best();
    CHECK(b.cmps == 3333 && b.cmpsStart != far);
}

// Random flying, told late, twice and out of order, comes to the same laps as
// told in order; also across the moment when the timer's clock goes round.
static void anyOrder() {
    std::mt19937 rnd(5);
    for (int round = 0; round < 200; ++round) {
        std::vector<Pass> all;
        const uint32_t from = round % 2 ? 10000u : 0u - 60000u;
        for (unsigned seat = 0; seat < 3; ++seat) {
            uint32_t ms = from + rnd() % 3000;
            for (int l = 0; l < 12; ++l) {
                Pass p;
                p.seat = (uint8_t)seat, p.mhz = (uint16_t)(5600 + 40 * seat);
                p.timer = kLap, p.id = (uint32_t)all.size() + 1, p.ms = ms;
                all.push_back(p);
                for (uint32_t timer : {kA, kB})
                    for (int k = rnd() % 10 ? 1 : (int)(rnd() % 3); k; --k) {
                        p.timer = timer, p.id = (uint32_t)all.size() + 1;
                        p.ms = ms + (timer == kA ? 3000 : 9000) + rnd() % 4000;
                        all.push_back(p);
                    }
                ms += rnd() % 8 ? 15000 + rnd() % 8000 : 2000 + rnd() % 80000;
            }
        }
        Track a(2), b(2);
        a.page.parts[0].fromMs = b.page.parts[0].fromMs = from;
        std::vector<Pass> mixed = all;
        for (size_t i = mixed.size(); i > 1; --i) std::swap(mixed[i - 1], mixed[rnd() % i]);
        for (const Pass& p : all) a.s->passed(p);
        for (size_t i = 0; i < mixed.size(); ++i) {
            b.s->passed(mixed[i]);
            if (rnd() % 4 == 0) b.s->work();
            if (rnd() % 4 == 0) b.s->passed(mixed[rnd() % (i + 1)]);
        }
        uint32_t end = from;
        for (const Pass& p : all) if ((int32_t)(p.ms - end) > 0) end = p.ms;
        a.heard(end), b.heard(end);
        for (unsigned seat = 0; seat < 3; ++seat) SAME(b.laps(seat), a.laps(seat));
        CHECK(a.laps(0).size() > 100);
    }
}

static void clockGoesRound() {
    Track t;
    t.page.parts[0].fromMs = 0u - 100000;
    t.pass(kLap, 0u - 20000), t.pass(kLap, 10000), t.pass(kA, 0u - 5000), t.pass(kLap, 40000), t.pass(kA, 12000);
    t.heard(0u - 20000), t.heard(40000);
    const Lap *a = t.lap(0u - 20000), *b = t.lap(10000);
    CHECK(a && a->settled && t.s->leg(*a, 0).ms == 15000 && t.s->leg(*a, 1).ms == 15000);
    CHECK(b && b->settled && t.s->leg(*b, 0).ms == 2000 && t.s->leg(*b, 1).ms == 28000);
}

// More passes than there is room for: laps that are over stay as they were,
// new ones are right, and nothing old is called missing.
static void fallsOut() {
    Track t;
    uint32_t ms = 10000;
    for (int l = 0; l < 150; ++l, ms += 20000) {
        // One falls out at a time, and the laps are made in between.
        t.pass(kLap, ms), t.s->work();
        t.pass(kLap, ms + 1000), t.s->work();   // too soon to count
        t.pass(kA, ms + 5000 + (uint32_t)l), t.s->work();
        t.heard(ms + 6000);
        if (l) {
            const Lap* lap = t.lap(ms - 20000);
            CHECK(lap && lap->settled && t.s->leg(*lap, 0).ms == 5000u + (uint32_t)l - 1 && lap->endMs == ms);
        }
    }
    unsigned over = 0;
    for (const Lap* l = t.s->after(0); l; l = t.s->after(l->n)) {
        CHECK(!l->gone);
        if (l->open) continue;
        ++over;
        CHECK(t.s->leg(*l, 0).why == Why::Ok && l->endMs - l->startMs == 20000);
    }
    CHECK(over == 149);
    // One from before what is held is not taken.
    CHECK(!t.s->tooLate());
    t.pass(kA, 20000);
    CHECK(t.s->tooLate() == 1 && t.s->leg(*t.lap(10000), 0).ms == 5000);
    // The oldest laps go when there are too many of them.
    for (int l = 0; l < 60; ++l, ms += 20000) t.pass(kLap, ms), t.pass(kA, ms + 5000), t.heard(ms + 6000), t.s->work();
    CHECK(!t.lap(10000) && t.lap(ms - 40000));
    unsigned held = 0;
    for (const Lap* l = t.s->after(0); l; l = t.s->after(l->n)) ++held;
    CHECK(held == kLaps);
}

// A lap somebody never finished is taken away once it has fallen out, however
// long a lap may be, and at most one a seat is being flown.
static void landed() {
    for (uint32_t limit : {60000u, 0u})
        for (unsigned others : {0u, 1u, 2u}) {
            Track t(others ? others : 1);
            t.page.parts[0].maxLapMs = limit;
            t.pass(kLap, 10000, 1, 5800);
            uint32_t ms = 11000, seen = 0;
            bool open = false, gone = false;
            const auto look = [&] {   // as a page does
                t.s->work();
                for (const Lap* l; (l = t.s->after(seen)); seen = l->n)
                    if (l->startMs == 10000) open |= l->open && !l->gone, gone = l->gone;
            };
            for (int l = 0; l < 45; ++l, ms += 20000) {
                for (unsigned seat : {0u, 2u, 3u, 4u, 5u, 6u, 7u}) {
                    const uint16_t mhz = (uint16_t)(5600 + seat);
                    t.pass(kLap, ms + seat, seat, mhz);
                    if (others) t.pass(kA, ms + 2000 + seat, seat, mhz);
                    if (others > 1) t.pass(kB, ms + 3000 + seat, seat, mhz);
                }
                t.heard(ms + 3100);
                look();
                if (!l) CHECK(open && !gone);
            }
            CHECK(gone);
            t.pass(kLap, ms, 1, 5800), t.pass(kLap, ms + 20000, 1, 5800);
            t.heard(ms + 30000);
            look();
            std::map<unsigned, unsigned> flying;
            for (const Lap* l = t.s->after(0); l; l = t.s->after(l->n)) flying[l->seat] += l->open && !l->gone;
            CHECK(flying[1] == 1);
            for (auto& [seat, n] : flying) CHECK(n <= 1);
        }
}

// Without a course it holds nothing, and works all the same.
static void memory() {
    Page page;
    Room room;
    {
        Splits s(page, room);
        const auto idle = [&] {
            Pass p;
            p.timer = kLap, p.id = 1, p.ms = 10000, p.mhz = 5658;
            s.passed(p), s.heard(kLap, 20000), s.rulesChanged(), s.fresh(), s.work();
            CHECK(!s.after(0) && !s.tooLate() && !s.best(0, [](void*, const Lap&) { return true; }, nullptr).have && room.held == 0);
        };
        idle();
        Course c;
        c.n = 2, c.timers[0].id = kLap, c.timers[1].id = kA;
        room.full = true;
        CHECK(!s.set(c) && !s.reserve() && !s.course().n);
        idle();
        room.full = false;
        for (int i = 0; i < 3; ++i) {
            CHECK(s.set(c) && room.held == 1 && s.course().n == 2);
            for (uint32_t k = 1; k <= 5; ++k) {
                Pass p;
                p.timer = kLap, p.id = (uint16_t)k, p.ms = k * 10000, p.mhz = 5658;
                s.passed(p);
            }
            s.work();
            CHECK(s.after(0));
            // Another one needs no more.
            room.full = true;
            c.timers[1].dm = 100 + (uint32_t)i;
            CHECK(s.set(c) && s.after(0));
            c.timers[1].id = c.timers[1].id == kA ? kB : kA;
            CHECK(s.set(c) && !s.after(0) && room.held == 1);
            room.full = false;
            CHECK(s.set(Course()));
            idle();
        }
        CHECK(s.reserve() && room.held == 1 && s.set(Course()) && !room.held);
        CHECK(s.set(c) && room.held == 1);
    }
    CHECK(!room.held);
}

static void anew() {
    Track t;
    t.pass(kLap, 10000), t.pass(kA, 15000), t.pass(kLap, 30000);
    t.heard(30000);
    const uint32_t n = (t.s->work(), t.s->changes());
    // Another timer on the course: from the beginning, and numbers go on.
    Course c = t.s->course();
    c.timers[1].id = kB;
    const uint32_t starts = t.s->starts();
    t.s->set(c);
    CHECK(t.s->starts() != starts && t.s->changes() > n);
    SAME(t.laps(), "");
    uint32_t ms;
    CHECK(!t.s->heardUpTo(0, &ms) && !t.s->heardUpTo(1, &ms));
    t.pass(kLap, 40000), t.pass(kA, 45000);   // A is not on it now
    SAME(t.laps(), "40000- flying flying");
    CHECK(t.lap(40000)->n > n);
    t.s->set(Course());
    t.pass(kLap, 60000);
    SAME(t.laps(), "");

    Course bad;
    bad.n = 1;
    CHECK(!bad.valid());
    bad.n = 2;
    CHECK(!bad.valid());   // the second without an id
    bad.timers[1].id = kA;
    CHECK(bad.valid());    // a lap timer without a pair
    bad.timers[0].id = kA;
    CHECK(!bad.valid());
    bad.timers[0].id = kLap, bad.timers[0].dm = kLongest + 1;
    CHECK(!bad.valid());
}

int main() {
    onePassCounts();
    edges();
    corrections();
    threeTimers();
    lapRules();
    channels();
    unknownChannels();
    speeds();
    bests();
    anyOrder();
    clockGoesRound();
    fallsOut();
    landed();
    memory();
    anew();
    printf("test_splits: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
