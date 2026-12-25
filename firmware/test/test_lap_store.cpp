// The laps on flash (src/lap_store.h).
#include "lap_store.h"

#include "channels.h"

#include <stdio.h>

#include <algorithm>
#include <memory>
#include <random>

#include "fake_lap_flash.h"

using namespace laps;
using Wrote = Store::Wrote;

static int checks = 0, fails = 0;
#define CHECK(c) (++checks, (c) ? (void)0 : (++fails, (void)printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c)))

static std::mt19937 rnd(5);

static Record lap(uint32_t n, uint16_t start = 77) { return passRecord(start, (uint16_t)n, n % 8, 1000 * n + 7, (uint16_t)(500 + n % 3000), (uint16_t)(n % 9 ? 5180 + n % 738 : 0)); }

// All given out, the oldest first.
static std::vector<Record> all(Store& s) {
    std::vector<Record> v;
    Record r;
    Place last = 0xFFFFFFFF;
    for (Place at = 0; s.before(&at, &r) > 0;) {
        CHECK(at < last);
        last = at;
        v.push_back(r);
    }
    std::reverse(v.begin(), v.end());
    return v;
}
static bool same(const std::vector<Record>& v, uint32_t from, uint32_t to) {
    if (v.size() != to - from) return false;
    for (uint32_t i = 0; i < v.size(); ++i)
        if (!(v[i] == lap(from + i))) return false;
    return true;
}
// A pass's channel and signal share their bits: every channel the receiver
// takes, and any signal.
static void channel() {
    for (unsigned mhz = channels::kMinMhz; mhz <= channels::kMaxMhz; ++mhz)
        for (unsigned peak : {0u, 1u, 900u, 4092u, 4095u}) {
            const Record r = passRecord(77, 5, 7, 1234, (uint16_t)peak, (uint16_t)mhz);
            CHECK(mhzOf(r) == mhz && peakOf(r) == peak && r.low == 7 && r.ms == 1234 && r.number == 5);
        }
    CHECK(mhzOf(passRecord(77, 5, 7, 1234, 4095, 0)) == 0 && peakOf(passRecord(77, 5, 7, 1234, 65535, 5658)) == 4095);
    CHECK(mhzOf(passRecord(77, 5, 7, 1234, 65535, 5658)) == 5658);
}

static void ahead(Store& s, unsigned n) {
    while (s.wantsErase(n)) CHECK(s.eraseOne());
}

static void keeps() {
    FakeFlash f(32);
    Store s;
    CHECK(s.begin(f, 4711) && s.ready() && s.passes() == 0 && all(s).empty() && s.room() == 0 && !s.clearing());
    CHECK(s.write(lap(0)) == Wrote::NoRoom && !f.writes);   // nothing is trusted to be blank
    ahead(s, 8);
    CHECK(f.erases == 8 && s.room() == 8 * 255);
    for (uint32_t i = 0; i < 600; ++i) CHECK(s.write(lap(i)) == Wrote::Yes);
    CHECK(f.erases == 8 && s.passes() == 600 && same(all(s), 0, 600));
    Store again;   // a new start
    CHECK(again.begin(f, 4711) && again.passes() == 600 && same(all(again), 0, 600) && again.room() == 8 * 255 - 600);
    CHECK(again.has(77) && !again.has(78));
    CHECK(again.write(lap(600)) == Wrote::Yes && same(all(again), 0, 601) && !f.outside);
}

static void kinds() {
    FakeFlash f(8);
    Store s;
    CHECK(s.begin(f, 4711));
    ahead(s, 3);
    Record round, date, none;
    round.kind = Kind::RoundStart, round.start = 9, round.number = 4, round.ms = 0xFEDCBA98, round.value = 0x7FFF, round.low = 7, round.more = 50;
    CHECK(dateRecord(9, 5000, 1798012345678, 3, &date) && date.ms == 4322 && utcOf(date) == 1798012345000 && date.more == 3);
    CHECK(!dateRecord(9, 500, 1798012345678, 3, &none) && !dateRecord(9, 5000, -5, 3, &none) && !dateRecord(9, 5000, 4294967296000, 3, &none));
    CHECK(s.write(round) == Wrote::Yes && s.write(date) == Wrote::Yes && s.write(lap(3)) == Wrote::Yes);
    Store b;
    CHECK(b.begin(f, 4711) && b.passes() == 1);
    const auto v = all(b);
    CHECK(v.size() == 3 && v[0] == round && v[1] == date && v[2] == lap(3));
}

// Round and round: the oldest go, the wear is even, starts in between.
static void full() {
    FakeFlash f(32);
    auto s = std::make_unique<Store>();
    CHECK(s->begin(f, 4711));
    uint32_t n = 0;
    for (int turn = 0; turn < 400; ++turn) {
        const unsigned before = f.erases;
        ahead(*s, 8);
        CHECK(f.erases - before <= 8);
        for (unsigned i = rnd() % 900; i--;) CHECK(s->write(lap(n++)) == Wrote::Yes);
        if (turn % 3 == 0) {
            s = std::make_unique<Store>();
            CHECK(s->begin(f, 4711));
        }
        const auto v = all(*s);
        CHECK(v.size() == s->passes() && v.size() >= std::min<size_t>(n, 23 * 255));
        CHECK(same(v, n - (uint32_t)v.size(), n));
    }
    CHECK(n > 5 * 32 * 255 && f.erases <= n / 255 + 9 && !f.outside);
    // No block ready: it says so, and what is there stays.
    while (s->write(lap(n)) == Wrote::Yes) ++n;
    CHECK(s->room() == 0);
    const auto bytes = f.bytes;
    CHECK(s->write(lap(n)) == Wrote::NoRoom && f.bytes == bytes && s->passes() == 32 * 255);
    CHECK(s->eraseOne() && s->write(lap(n)) == Wrote::Yes && s->passes() == 31 * 255 + 1);
}

// What was there before any of this, as a timer flashed over USB may have it.
static void oldBytes() {
    for (int i = 0; i < 40; ++i) {
        FakeFlash f(32, (uint8_t)(i == 0 ? 0 : 0xFF));
        if (i) for (auto& b : f.bytes) b = (uint8_t)(i % 2 ? rnd() : rnd() % 4 ? 0xFF : rnd());
        Store s;
        CHECK(s.begin(f, 4711) && s.passes() == 0 && all(s).empty() && s.room() == 0 && !s.has(0) && !s.has(0xFFFF));
        ahead(s, 8);
        CHECK(s.write(lap(1)) == Wrote::Yes);
        Store b;
        CHECK(b.begin(f, 4711) && same(all(b), 1, 2) && b.room() == 8 * 255 - 1);
        ahead(b, 31);
        CHECK(b.room() == 32 * 255 - 1 && same(all(b), 1, 2));
    }
}

// The power goes at every byte of a write and of an erase: all that was
// saved is there, nothing else, and it goes on.
static void cut() {
    FakeFlash f(4);
    Store s;
    CHECK(s.begin(f, 4711));
    ahead(s, 1);
    uint32_t n = 0;
    while (s.room() > 3) CHECK(s.write(lap(n++)) == Wrote::Yes);
    for (long at = 0; at <= 16; ++at) {
        FakeFlash g = f;
        Store c;
        CHECK(c.begin(g, 4711));
        g.cutAfter = at;
        bool gone = false;
        try { c.write(lap(n)); } catch (PowerCut&) { gone = true; }
        CHECK(gone == (at < 16));
        g.cutAfter = -1;
        Store b;
        CHECK(b.begin(g, 4711));
        const bool whole = b.passes() == n + 1;
        CHECK(whole || at < 16);
        CHECK(same(all(b), 0, whole ? n + 1 : n));
        CHECK(b.write(lap(n + whole)) == Wrote::Yes && same(all(b), 0, n + 1 + whole));
    }
    // The erase takes the oldest block of a full ring; then its header is written.
    while (n < 1500 || s.room()) {
        if (!s.room()) CHECK(s.eraseOne());
        CHECK(s.write(lap(n++)) == Wrote::Yes);
    }
    const auto held = all(s);
    CHECK(held.size() == 4 * 255 && same(held, n - 4 * 255, n));
    for (long at = 0; at <= (long)kBlock + 16; at += at < 40 || at > (long)kBlock - 20 ? 1 : 97) {
        FakeFlash g = f;
        g.bytes = f.bytes;
        Store c;
        CHECK(c.begin(g, 4711) && all(c) == held);
        g.cutAfter = at;
        try { c.eraseOne(); } catch (PowerCut&) {}
        g.cutAfter = -1;
        Store b;
        CHECK(b.begin(g, 4711));
        const auto v = all(b);
        CHECK(v.size() >= 3 * 255 && v.size() <= 4 * 255 && std::equal(v.rbegin(), v.rend(), held.rbegin()));
        CHECK(b.room() || b.eraseOne());
        CHECK(b.write(lap(9)) == Wrote::Yes && all(b).back() == lap(9) && b.passes() == 3 * 255 + 1);
    }
}

static void faults() {
    FakeFlash f(8);
    Store s;
    CHECK(s.begin(f, 4711));
    ahead(s, 2);
    f.refuse = 2;   // the third place takes it
    CHECK(s.write(lap(0)) == Wrote::Yes && s.failures() == 2);
    f.refuse = 3;
    CHECK(s.write(lap(1)) == Wrote::Failed && s.failures() == 5);
    CHECK(s.write(lap(1)) == Wrote::Yes);
    f.stuckAt = kBlock + 16 + 16 * 7 + 1;   // in the next record: seven places are used
    CHECK(s.write(lap(2)) == Wrote::Yes && same(all(s), 0, 3) && s.failures() == 6);
    Store b;
    CHECK(b.begin(f, 4711) && same(all(b), 0, 3) && b.write(lap(3)) == Wrote::Yes && same(all(b), 0, 4));
    f.eraseFails = true;
    CHECK(!b.eraseOne() && b.failures() == 1 && b.wantsErase(8));
    f.eraseFails = false;
    CHECK(b.eraseOne());
    f.stuckAt = ~0u;
    f.dirtyAt = 4 * kBlock + 4000;   // of the next block: not used until it comes out blank
    CHECK(!b.eraseOne() && b.failures() == 2);
    f.dirtyAt = ~0u;
    CHECK(b.eraseOne());
    f.readFails = true;
    Store c;
    CHECK(!c.begin(f, 4711) && !c.ready() && c.write(lap(4)) == Wrote::Failed && !c.eraseOne() && !c.wantsErase(8) && c.passes() == 0 && !c.has(77) &&
          c.clear(1, 1) == Wrote::Failed && !c.clearing() && all(c).empty());
    // Sizes it cannot use.
    for (unsigned blocks : {0u, 3u, 65u}) {
        FakeFlash g(blocks);
        CHECK(!c.begin(g, 4711) && !c.ready() && !g.writes && !g.erases);
    }
}

// Whether the raw bytes hold the ms of this lap.
static bool there(const FakeFlash& f, uint32_t n) {
    const uint32_t ms = lap(n).ms;
    for (size_t i = 0; i + 16 <= f.bytes.size(); i += 16)
        if (!memcmp(&f.bytes[i + 4], &ms, 4)) return true;
    return false;
}

// Forgotten at once up to the place named, and gone for good when it says so,
// without an erase.
static void clears() {
    FakeFlash f(32);
    Store s;
    CHECK(s.begin(f, 4711) && !s.newest() && s.clear(5, 77) == Wrote::Yes && !s.clearing() && !f.writes);   // nothing to forget
    ahead(s, 8);
    Record r;
    std::vector<Place> places;
    for (uint32_t i = 0; i < 700; ++i) CHECK(s.write(lap(i)) == Wrote::Yes), places.push_back(s.newest());
    const Place upTo = places[599];
    CHECK(s.clear(upTo, 77) == Wrote::Yes && s.passes() == 100 && s.clearing());
    const auto before = [&](Place at) { return s.before(&at, &r) > 0 ? at : 0; };
    CHECK(before(0) == after(places[699]) && r.kind == Kind::Cleared && r.ms == upTo && r.start == 77);
    CHECK(before(places[600]) == 0 && before(places[300]) == 0 && before(places[601]) == places[600]);
    CHECK(s.write(lap(700)) == Wrote::Yes && all(s).size() == 102);
    const unsigned erases = f.erases;
    const auto bytes = f.bytes;
    // The power goes anywhere on the way: it goes on where it was.
    for (long cutAt : {0L, 1L, 255L, 256L, 5000L, 9583L, 9584L, 9599L, 9600L, -1L}) {
        f.bytes = bytes;
        Store b;
        CHECK(b.begin(f, 1) && b.clearing() && b.passes() == 101 && b.has(77) && there(f, 0) && there(f, 599));
        f.cutAfter = cutAt;
        try {
            while (b.clearing()) {
                const unsigned w = f.writes;
                CHECK(b.wipeSome() && f.writes - w <= 1);
            }
        } catch (PowerCut&) {}
        const bool whole = f.cutAfter > 0 || cutAt < 0;
        f.cutAfter = -1;
        Store c;
        CHECK(c.begin(f, 1) && c.area() == s.area() && c.passes() == 101 && all(c).size() == 102 && c.newest() == s.newest());
        CHECK(!whole || !c.clearing());
        for (unsigned n = 0; c.clearing(); ++n) CHECK(n < 60 && c.wipeSome());
        for (uint32_t n = 0; n < 600; ++n) CHECK(!there(f, n));
        CHECK(there(f, 600) && there(f, 700) && f.erases == erases && !c.wantsErase(5));
        const auto after = f.bytes;
        CHECK(c.wipeSome() && f.bytes == after);
        Store d;
        CHECK(d.begin(f, 1) && !d.clearing() && all(d) == all(c));
        CHECK(d.write(lap(701)) == Wrote::Yes && d.passes() == 102);
        // An older place later: nothing comes back. Then all.
        CHECK(d.clear(places[10], 77) == Wrote::Yes && d.passes() == 102 && !d.clearing());
        CHECK(d.clear(0xFFFFFFFF, 77) == Wrote::Yes && d.passes() == 0 && all(d).size() == 1);
        while (d.clearing()) CHECK(d.wipeSome());
        CHECK(!there(f, 600) && !there(f, 701));
    }
    // A page that does not take it: it says so, and still that it clears.
    CHECK(s.begin(f, 4711) && s.write(lap(800)) == Wrote::Yes && s.clear(s.newest(), 77) == Wrote::Yes);
    f.refuse = 1;
    CHECK(!s.wipeSome() && s.failures() == 1 && s.clearing() && s.wipeSome() && s.wipeSome() && !s.clearing() && !there(f, 800));
    f.refuse = 3;
    CHECK(s.write(lap(801)) == Wrote::Yes || !f.refuse);
}

// The same all the way round the ring, at any moment.
static void clearsAnywhere() {
    FakeFlash f(6);
    auto s = std::make_unique<Store>();
    CHECK(s->begin(f, 4711));
    std::vector<std::pair<Place, uint32_t>> wrote;   // every lap there has been
    Place limit = 0;
    uint32_t n = 0;
    for (int turn = 0; turn < 4000; ++turn) {
        for (unsigned i = rnd() % 60; i--;) {
            if (!s->room()) CHECK(s->eraseOne());
            CHECK(s->write(lap(n)) == Wrote::Yes && (wrote.empty() || s->newest() > wrote.back().first));
            wrote.push_back({s->newest(), n++});
        }
        if (rnd() % 25 == 0 && wrote.size() > 300) {
            const Place to = wrote[wrote.size() - 1 - rnd() % 300].first;
            if (!s->room()) CHECK(s->eraseOne());
            CHECK(s->clear(to, 77) == Wrote::Yes);
            limit = std::max(limit, to);
        }
        for (unsigned i = rnd() % 4; i--;) CHECK(s->wipeSome());
        if (rnd() % 10 == 0) s = std::make_unique<Store>(), CHECK(s->begin(f, rnd()));
        if (turn % 20) continue;
        std::vector<uint32_t> want, got;
        Record r;
        for (Place at = 0; s->before(&at, &r) > 0;) {
            if (r.kind == Kind::Pass) got.push_back(r.ms);
            CHECK(at > limit);
        }
        for (size_t i = wrote.size(); i-- && wrote[i].first > limit && want.size() < got.size();) want.push_back(lap(wrote[i].second).ms);
        CHECK(got == want && got.size() == s->passes());
    }
    CHECK(!f.outside && n > 60000);
}

// Those side by side and of one start, across blocks too.
static void runs() {
    FakeFlash f(8);
    Store s;
    CHECK(s.begin(f, 4711));
    ahead(s, 4);
    Record r[8];
    Place first = 0;
    CHECK(!s.run(0, r, 4, &first));
    for (uint32_t i = 0; i < 300; ++i) {
        if (i == 270) f.refuse = 1;   // a place is left out
        s.write(lap(i, i < 200 ? 5 : 6));
    }
    uint32_t seen = 300;
    unsigned shorter = 0;
    for (Place at = 0;;) {
        const int n = s.run(at, r, 4, &first);
        CHECK(n >= 0);
        if (n <= 0) break;
        shorter += n < 4;
        Place place = first;
        for (int k = 0; k < n; ++k) {
            Record one;
            --seen;
            CHECK(r[k] == lap(seen, seen < 200 ? 5 : 6) && r[k].start == r[0].start);
            Place next = after(place);
            CHECK(s.before(&next, &one) == 1 && next == place && one == r[k]);   // each one at the place before
            at = place;
            place = place % 256 ? place - 1 : place - 2;
        }
    }
    CHECK(!seen && shorter == 2);
    // One that cannot be read is no end, and no shorter page: the copy at a
    // base station would take it for all there is.
    for (unsigned good : {0u, 1u, 3u}) {
        Record one;
        Place at = 0;
        const uint32_t failures = s.failures();
        f.readsLeft = good;
        CHECK(s.run(0, r, 4, &first) == -1 && s.failures() == failures + 1);
        CHECK(s.before(&at, &one) == -1);
        f.readsLeft = ~0u;
    }
    CHECK(s.run(0, r, 4, &first) == 4);
}

// Two areas never have one id by rule, and blocks of another one are not ours.
static void areas() {
    FakeFlash f(4), g(4);
    Store s, t;
    CHECK(s.begin(f, 0) && s.area() == 1 && t.begin(g, 0xFFFFFFFF) && t.area() >= 1 && t.area() <= kAreas && t.area() != s.area());
    for (Store* x : {&s, &t})
        for (uint32_t i = 0; i < 600; ++i) {
            if (!x->room()) CHECK(x->eraseOne());
            CHECK(x->write(lap(i, x == &s ? 1 : 2)) == Wrote::Yes);
        }
    std::copy(g.bytes.begin() + kBlock, g.bytes.begin() + 2 * kBlock, f.bytes.begin() + kBlock);   // the oldest of the other
    Store b;
    CHECK(b.begin(f, 9) && b.area() == s.area() && !b.has(2) && b.passes() == 600 - 255);
}

// The area next to others: nothing beside it is touched, at any number.
static void inside() {
    struct Part : Flash {
        FakeFlash whole{12};
        uint32_t size() const override { return 4 * kBlock; }
        bool read(uint32_t at, void* out, size_t n) override { return whole.read(at + 4 * kBlock, out, n); }
        bool write(uint32_t at, const void* p, size_t n) override { return whole.write(at + 4 * kBlock, p, n); }
        bool erase(uint32_t at) override { return whole.erase(at + 4 * kBlock); }
    } p;
    for (auto& b : p.whole.bytes) b = (uint8_t)rnd();
    const auto before = p.whole.bytes;
    Store s;
    CHECK(s.begin(p, 4711));
    for (uint32_t n = 0; n < 20000; ++n) {
        if (!s.room()) CHECK(s.eraseOne());
        CHECK(s.write(lap(n)) == Wrote::Yes);
    }
    const auto& now = p.whole.bytes;
    CHECK(std::equal(before.begin(), before.begin() + 4 * kBlock, now.begin()));
    CHECK(std::equal(before.begin() + 8 * kBlock, before.end(), now.begin() + 8 * kBlock));
}

int main() {
    channel();
    keeps();
    kinds();
    full();
    oldBytes();
    cut();
    faults();
    clears();
    clearsAnywhere();
    areas();
    runs();
    inside();
    printf("test_lap_store: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
