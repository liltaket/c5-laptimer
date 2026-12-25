// The timer's power modes on flash (src/mode_saver.h), and as /api/modes tells
// them (src/mode_json.h).
#include "mode_saver.h"
#include "power_plan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "fake_lap_flash.h"
#include "mode_json.h"

using namespace modes;
using laps::Kind;
using laps::Place;
using laps::Placed;
using laps::Record;
using May = laps::Quiet::May;

static int checks = 0, fails = 0;
#define CHECK(c) (++checks, (c) ? (void)0 : (++fails, (void)printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c)))

constexpr uint32_t kMin = 60000, kHour = 60 * kMin;
constexpr int64_t kDay0 = 1798000000000;

struct Timer : laps::Clock {
    FakeFlash flash;
    Kept kept = {0x55555555, 0x55555555, 0x5555};   // as the memory is after a power loss
    Saver saver;
    uint16_t start = 0;
    uint32_t ms = 0;
    int64_t utc = kDay0;   // the world's, at ms
    bool dated = true;
    May may = May::Yes;
    Now now;

    explicit Timer(unsigned blocks = 14, uint8_t with = 0xFF) : flash(blocks, with) { now.battery.mv = 3800, now.battery.pct = 50; }
    bool date(Record* out) override { return dated && laps::dateRecord(start, ms, utc, 2, out); }
    bool begin(Why ended, uint32_t offMs = 0) {
        utc += offMs;
        ++start;
        ms = 0;
        saver = Saver();
        const bool ok = saver.begin(flash, 77, &kept);
        saver.started(start, ended);
        return ok;
    }
    void lost(uint32_t offMs) {
        kept = {0x55555555, 0x55555555, 0x5555};
        begin(Why::PowerLost, offMs);
    }
    void run(uint32_t forMs, uint32_t step = 100) {
        for (; forMs >= step; forMs -= step) ms += step, utc += step, saver.tick(ms, now, *this, may);
    }
    void go(Mode m, Why why, uint32_t forMs, uint32_t step = 100) {
        now.mode = m, now.why = why;
        run(forMs, step);
    }
    // All of it, the oldest first, without the dates.
    std::vector<Record> all() {
        std::vector<Record> v;
        Record r;
        for (Place at = 0; saver.store().before(&at, &r) > 0;)
            if (r.kind != Kind::Date) v.insert(v.begin(), r);
        return v;
    }
    std::vector<Record> changes() {
        std::vector<Record> v;
        for (const Record& r : all())
            if (r.kind == Kind::Mode) v.push_back(r);
        return v;
    }
};

static bool is(const Record& r, uint16_t start, uint32_t ms, Mode m, Why why) {
    const Now n = nowOf(r);
    const bool ok = r.kind == Kind::Mode && r.start == start && r.ms == ms && n.mode == m && n.why == why;
    if (!ok) printf("  is start %u ms %u mode %d why %d\n", r.start, (unsigned)r.ms, (int)n.mode, (int)n.why);
    return ok;
}

struct Text : modejson::Out {
    std::string s;
    size_t longest = 0;
    void add(const char* t) override { s += t, longest = strlen(t) > longest ? strlen(t) : longest; }
};
struct OnFlash : modejson::Log {
    laps::Store& store;
    Place cut = 0;   // nothing joins over this place
    bool fails = false;
    explicit OnFlash(laps::Store& s) : store(s) {}
    int read(Place before, Placed* out, unsigned n) override {
        unsigned k = 0;
        int got = 1;
        while (k < n && (got = store.before(&before, &out[k].r)) > 0) out[k++].at = before;
        return got < 0 ? -1 : (int)k;
    }
    bool joined(Place a, Place b) override { return !(b < cut && cut <= a); }
    bool all(void (*f)(void*, Place, const Record&), void* me) override { return !fails && store.all(f, me); }
};
static std::string ask(Timer& t, long before, Place cut = 0) {
    Text out;
    OnFlash log(t.saver.store());
    log.cut = cut;
    modejson::Head head;
    head.all = !t.saver.missing(), head.newest = t.saver.store().newest();
    head.seen = true, head.start = t.start, head.seenMs = t.ms;
    CHECK(modejson::answer(&log, head, before, out) && out.longest < modejson::kPartCap - 1);
    return out.s;
}
static bool has(const std::string& s, const char* what) {
    const bool is = s.find(what) != std::string::npos;
    if (!is) printf("  not there: %s\n  in %.900s\n", what, s.c_str());
    return is;
}
// The value of a number in each item, by the item's mode: what a page adds up.
struct Sums { long long ms[5] = {}, unknownLengths = 0; unsigned items = 0; };
static Sums sums(Timer& t) {
    static const char* const names[] = {"unknown", "awake", "rest", "cable", "off"};
    Sums s;
    long before = 0;
    for (bool more = true; more;) {
        const std::string a = ask(t, before);
        more = a.find("\"more\":true") != std::string::npos;
        for (size_t at = 0; (at = a.find("{\"at\":", at)) != std::string::npos; ++at) {
            const std::string one = a.substr(at, a.find('}', at) - at);
            before = atol(one.c_str() + 6);
            ++s.items;
            int m = 0;
            while (one.find("\"mode\":\"" + std::string(names[m])) == std::string::npos) ++m;
            const size_t f = one.find("\"for_ms\":") + 9, seen = one.find("\"seen_ms\":");
            if (one[f] != 'n') s.ms[m] += atoll(one.c_str() + f);
            else if (seen != std::string::npos && one[seen + 10] != 'n') s.ms[m] += atoll(one.c_str() + seen + 10);
            else ++s.unknownLengths;
        }
    }
    return s;
}

static void codes() {
    for (int mv : {0, 2310, 2600, 3300, 3580, 4208, 4850})
        for (int pct : {-1, 0, 1, 99, 100})
            for (int temp : {-99, -10, 0, 27, 80, 155}) {
                Now n;
                n.mode = Mode::Awake, n.why = Why::Signal, n.seat = 7;
                n.battery = {(uint16_t)mv, pct, true, temp, mv > 4000};
                const Record r = record(Kind::Mode, 9, 5, n);
                const Now b = nowOf(r);
                CHECK(b.mode == n.mode && b.why == n.why && b.seat == 7 && b.battery.pct == pct && b.battery.charging == n.battery.charging);
                CHECK(b.battery.haveTemp && b.battery.tempC == temp && b.battery.mv <= mv && mv - b.battery.mv < 10);
            }
    Now n;
    n.why = Why::Signal, n.seat = 7, n.savings = 3;   // a reading has the savings, a change what changed it
    const Now reading = nowOf(record(Kind::Battery, 1, 1, n)), change = nowOf(record(Kind::Mode, 1, 1, n));
    CHECK(reading.savings == 3 && reading.why == Why::None && !reading.seat);
    CHECK(!change.savings && change.why == Why::Signal && change.seat == 7);
    n = Now();
    CHECK(!nowOf(record(Kind::Mode, 1, 1, n)).battery.haveTemp && !nowOf(record(Kind::Mode, 1, 1, n)).battery.mv);
    n.battery.mv = 100;   // out of range is not "not known"
    CHECK(nowOf(record(Kind::Mode, 1, 1, n)).battery.mv == 2310);
    Record r;   // of a newer timer
    r.kind = Kind::Mode, r.low = 15, r.more = 31;
    CHECK(nowOf(r).mode == Mode::Unknown && nowOf(r).why == Why::None);
}

// Which savings were in use, with each reading of the battery.
static void savings() {
    Timer t;
    CHECK(t.begin(Why::PowerLost));
    t.go(Mode::Awake, Why::None, 11 * kMin);
    t.now.savings = plan::kGps;
    t.go(Mode::Awake, Why::None, 10 * kMin);
    t.now.savings = plan::kCable;
    t.go(Mode::Awake, Why::None, 10 * kMin);
    t.now.savings = plan::kGps | plan::kCable;
    t.go(Mode::Awake, Why::None, 10 * kMin);
    const std::string a = ask(t, 0);
    for (const char* s : {"\"saving\":[]", "\"saving\":[\"gps\"]", "\"saving\":[\"cable\"]", "\"saving\":[\"gps\",\"cable\"],\"last\":true"}) CHECK(has(a, s));
    CHECK(has(a, "\"why\":\"start\",\"for_ms\":600000,\"mv\":3800,\"pct\":50,\"temp_c\":null,\"charging\":false}"));
}

// A day: what changed, when, why, and what the page adds up.
static void aDay() {
    Timer t;
    CHECK(t.begin(Why::PowerLost));
    t.go(Mode::Unknown, Why::None, 2000);   // the charger has not answered yet
    CHECK(t.all().empty());
    t.go(Mode::Awake, Why::None, 10 * kMin - 2000);
    t.go(Mode::Rest, Why::Idle, kHour);
    t.now.seat = 5;
    t.go(Mode::Awake, Why::Signal, 20 * kMin);
    t.now.seat = 0;
    t.go(Mode::Unknown, Why::None, kMin);   // no answer for a while: as it was
    t.now.battery.charging = true;
    t.go(Mode::Cable, Why::Usb, 2 * kHour);
    t.now.battery.charging = false;
    t.go(Mode::Awake, Why::Race, 5 * kMin);   // the race was before
    t.go(Mode::Off, Why::Asked, 12000);
    const std::vector<Record> v = t.changes();
    CHECK(v.size() == 6);
    if (v.size() != 6) return;
    CHECK(is(v[0], 1, 0, Mode::Awake, Why::Start));
    CHECK(is(v[1], 1, 10 * kMin + 100, Mode::Rest, Why::Idle));
    CHECK(is(v[2], 1, 70 * kMin + 100, Mode::Awake, Why::Signal) && nowOf(v[2]).seat == 5);
    CHECK(is(v[3], 1, 91 * kMin + 100, Mode::Cable, Why::Usb) && nowOf(v[3]).battery.charging);
    CHECK(is(v[4], 1, 211 * kMin + 100, Mode::Awake, Why::Unplugged));
    CHECK(is(v[5], 1, 216 * kMin + 100, Mode::Off, Why::Asked));
    CHECK(!t.saver.missing());

    t.lost(8 * kHour - 12000);   // off until the power came
    t.go(Mode::Cable, Why::Poe, kHour);
    CHECK(t.changes().size() == 7 && is(t.changes()[6], 2, 0, Mode::Cable, Why::Poe));
    const Sums s = sums(t);
    CHECK(s.ms[1] == 36 * kMin + 100 && s.ms[2] == kHour && s.ms[3] == 3 * kHour && !s.ms[0] && !s.unknownLengths);
    CHECK(llabs(s.ms[4] - 8 * (long long)kHour) <= 1000);   // the dates are to a second
    const std::string a = ask(t, 0);
    CHECK(has(a, "{\"log\":{\"works\":true,\"all\":true,\"newest\":"));
    CHECK(has(a, "\"mode\":\"awake\",\"why\":\"signal\",\"seat\":5,\"for_ms\":"));
    CHECK(has(a, "\"mv\":3800,\"pct\":50,\"temp_c\":null,\"charging\":true}"));
    CHECK(has(a, "\"last\":true,\"seen_ms\":") && has(a, "\"from\":\"ntp\""));
}

// A start that ended without a word: not known, from the last moment known.
static void endings() {
    for (const Why why : {Why::Restart, Why::Crash, Why::None}) {
        Timer t;
        t.begin(Why::PowerLost);
        t.go(Mode::Awake, Why::None, 25 * kMin + 300);
        t.begin(why, 9000);
        t.go(Mode::Awake, Why::None, 2 * kMin);
        const std::vector<Record> v = t.changes();
        CHECK(v.size() == 3 && is(v[1], 1, 25 * kMin + 300, Mode::Unknown, why) && is(v[2], 2, 0, Mode::Awake, Why::Start));
        const Sums s = sums(t);
        CHECK(s.ms[1] == 27 * kMin + 300 && llabs(s.ms[0] - 9000) <= 1000 && !s.unknownLengths);
    }
    Timer t;   // no power: the last record is all that is known
    t.begin(Why::PowerLost);
    t.go(Mode::Rest, Why::Idle, 25 * kMin);
    t.lost(5 * kHour);
    t.dated = false;
    t.go(Mode::Awake, Why::None, kMin);
    const std::vector<Record> v = t.changes();
    CHECK(v.size() == 3 && is(v[1], 1, 20 * kMin, Mode::Unknown, Why::PowerLost));
    Sums s = sums(t);
    CHECK(s.ms[2] == 20 * kMin && !s.ms[0] && !s.ms[4] && s.unknownLengths == 1);   // no date yet: no length
    CHECK(has(ask(t, 0), "\"utc\":null,\"from\":null"));
    t.dated = true;   // it comes late, and counts for all of the start
    t.run(2 * kMin);
    s = sums(t);
    CHECK(llabs(s.ms[0] - 5 * (long long)kHour - 5 * kMin) <= 1000 && !s.unknownLengths && ask(t, 0).find("\"utc\":null") == std::string::npos);

    Timer o;   // asked to turn off, and restarted instead: it never was
    o.begin(Why::PowerLost);
    o.go(Mode::Awake, Why::None, kMin);
    o.go(Mode::Off, Why::Asked, 5000);
    o.begin(Why::Restart);
    o.go(Mode::Awake, Why::None, kMin);
    CHECK(o.changes().size() == 4 && is(o.changes()[2], 1, kMin + 5000, Mode::Unknown, Why::Restart));

    Timer n;   // two starts in a row that never got to say anything
    n.begin(Why::PowerLost);
    n.go(Mode::Awake, Why::None, kMin);
    n.begin(Why::Crash), n.go(Mode::Unknown, Why::None, 500);
    n.begin(Why::Crash), n.go(Mode::Awake, Why::None, kMin);
    CHECK(n.changes().size() == 3 && nowOf(n.changes()[1]).mode == Mode::Unknown);

    Timer c;   // a charger that never answers
    c.begin(Why::PowerLost);
    c.now.battery = Battery();
    c.go(Mode::Unknown, Why::None, kHour);
    CHECK(c.all().size() == 1 && is(c.all()[0], 1, 0, Mode::Awake, Why::Start) && has(ask(c, 0), "\"mv\":null,\"pct\":null,\"temp_c\":null,\"charging\":null"));
}

static void flatBattery() {
    Timer t;
    t.begin(Why::PowerLost);
    t.go(Mode::Awake, Why::None, 3 * kMin);
    const unsigned writes = t.flash.writes, erases = t.flash.erases;
    Battery b;
    b.mv = 3280, b.pct = 0;
    t.saver.flat(t.ms, b);
    CHECK(t.flash.writes == writes + 1 && t.flash.erases == erases);   // one, and at once
    t.lost(10 * kHour);
    t.go(Mode::Cable, Why::Poe, kMin);
    CHECK(t.changes().size() == 3 && is(t.changes()[1], 1, 3 * kMin, Mode::Off, Why::Flat) && nowOf(t.changes()[1]).battery.mv == 3280);
    CHECK(llabs(sums(t).ms[4] - 10 * (long long)kHour) <= 1000);
    // It did not go off.
    t.go(Mode::Awake, Why::None, kMin);
    t.saver.flat(t.ms, b);
    const uint32_t at = t.ms;
    t.run(kFlatMs - 100);
    CHECK(t.changes().size() == 5);
    t.run(kMin);
    CHECK(t.changes().size() == 6 && is(t.changes()[5], 2, at + kFlatMs, Mode::Awake, Why::None));
    // One that cannot be written holds nothing up.
    t.flash.refuse = 1000;
    const unsigned before = t.flash.writes;
    t.saver.flat(t.ms, b);
    CHECK(t.flash.writes - before <= 3);
}

// Readings, the ring, and that it erases in quiet moments alone.
static void days() {
    Timer t(14, 0x00);   // whatever lay there
    t.begin(Why::PowerLost);
    CHECK(t.flash.erases == 1);
    t.go(Mode::Awake, Why::None, 30 * kMin);
    CHECK(t.all().size() == 4);   // one from the start, then every ten minutes
    unsigned day = 0;
    for (; day < 40; ++day)
        for (unsigned part = 0; part < 6; ++part) {
            t.go(Mode::Rest, Why::Idle, 3 * kHour, 1000);
            t.go(Mode::Awake, Why::Signal, kHour, 1000);
        }
    const std::vector<Record> v = t.all();
    const double held = (v.back().ms - v.front().ms) / 86400000.0;
    printf("  power modes: %u records over %.1f days, twelve changes a day\n", (unsigned)v.size(), held);
    CHECK(held > 20 && !t.flash.outside && !t.saver.missing());
    const Sums s = sums(t);
    CHECK(s.items == v.size() && s.ms[2] > 2.9 * s.ms[1] && s.ms[2] < 3.1 * s.ms[1] && !s.unknownLengths);

    Timer busy;   // somebody always flies
    busy.begin(Why::PowerLost);
    busy.may = May::No;
    const unsigned erases = busy.flash.erases;
    for (unsigned i = 0; i < 60; ++i) busy.go(i % 2 ? Mode::Awake : Mode::Cable, Why::Usb, kHour, 1000);
    CHECK(busy.flash.erases == erases && busy.saver.missing());   // no room left, and it says so
    const std::vector<Record> was = busy.changes();
    busy.may = May::Yes;
    busy.run(2 * kHour);
    CHECK(!busy.saver.missing());
    // What was not saved is not known, and never the mode before going on.
    const std::vector<Record> now = busy.changes();
    bool unknown = false;
    for (size_t i = was.size(); i < now.size(); ++i) unknown |= nowOf(now[i]).mode == Mode::Unknown;
    CHECK(unknown && nowOf(now.back()).mode == Mode::Awake);
}

static void loosePlug() {
    Timer t;
    t.begin(Why::PowerLost);
    t.go(Mode::Awake, Why::None, kMin);
    for (unsigned i = 0; i < 30 * 50; ++i) t.go(i % 2 ? Mode::Awake : Mode::Cable, Why::Usb, 2000);
    CHECK(t.changes().size() <= kChangesAnHour + 1 && t.saver.missing());
    t.go(Mode::Awake, Why::None, 2 * kHour);
    const std::vector<Record> v = t.changes();
    CHECK(!t.saver.missing() && nowOf(v[v.size() - 2]).mode == Mode::Unknown && nowOf(v.back()).mode == Mode::Awake);
    const Sums s = sums(t);
    CHECK(s.ms[0] > 30 * kMin && s.ms[0] <= (long long)kHour && !s.unknownLengths);
}

static void faults() {
    Timer t;
    t.begin(Why::PowerLost);
    t.go(Mode::Awake, Why::None, kMin);
    t.flash.refuse = 3;   // a whole try of it
    t.go(Mode::Rest, Why::Idle, 5000);
    CHECK(t.changes().size() == 1 && t.saver.missing());
    t.run(20000);
    CHECK(t.changes().size() == 2 && !t.saver.missing() && is(t.changes()[1], 1, kMin + 100, Mode::Rest, Why::Idle));
    t.flash.readFails = true;
    Kept kept = {};
    Saver s;
    CHECK(!s.begin(t.flash, 1, &kept));
    s.started(5, Why::None);   // nothing is saved then
    s.tick(100, t.now, t, May::Yes);
    s.flat(200, Battery());
    CHECK(kept.start == 0);
    Text out;
    modejson::Head head;
    CHECK(modejson::answer(nullptr, head, 0, out) && out.s == "{\"log\":{\"works\":false,\"all\":false,\"newest\":0}}");

    // The power goes at any byte of a write or an erase.
    for (long cut = 0; cut < 200; ++cut) {
        Timer p(4);
        p.begin(Why::PowerLost);
        p.go(Mode::Awake, Why::None, 3000);
        p.flash.cutAfter = cut;
        try {
            for (unsigned i = 0; i < 20; ++i) p.go(i % 2 ? Mode::Awake : Mode::Rest, Why::Idle, 3000);
        } catch (const PowerCut&) {
        }
        p.flash.cutAfter = -1;
        const size_t had = p.changes().size();
        p.lost(kHour);
        p.go(Mode::Awake, Why::None, kMin);
        const std::vector<Record> v = p.changes();
        CHECK(v.size() >= had + 1 && v.back().start == 2 && nowOf(v[v.size() - 2]).mode == Mode::Unknown && sums(p).ms[0] >= 0);
    }
}

static void answers() {
    Timer t;
    t.begin(Why::PowerLost);
    t.go(Mode::Awake, Why::None, 16 * kHour, 1000);
    CHECK(sums(t).items == t.all().size() && sums(t).ms[1] == 16 * (long long)kHour);   // over the ends of answers too
    // Something is missing: the one before it has no length.
    Record r;
    Place cut = 0;
    for (int i = 0; i < 3; ++i) CHECK(t.saver.store().before(&cut, &r) > 0);
    const std::string a = ask(t, 0, cut);
    CHECK(has(a, "{\"gap\":true}") && has(a, "\"for_ms\":null") && has(a, "\"more\":true"));
    CHECK(has(ask(t, cut, cut), "\"items\":[{\"gap\":true},{\"at\":"));
    // The head alone, and one that cannot be read to its end.
    CHECK(ask(t, -1).find("items") == std::string::npos);
    OnFlash log(t.saver.store());
    log.fails = true;
    Text out;
    CHECK(!modejson::answer(&log, modejson::Head(), 0, out));
    // Another start than the one last heard, or one not heard at all.
    log.fails = false;
    modejson::Head head;
    head.seen = true, head.start = 99, head.seenMs = 0xFFFFFFFF;
    Text other;
    CHECK(modejson::answer(&log, head, 0, other) && has(other.s, "\"last\":true,\"seen_ms\":null"));
}

int main() {
    codes();
    savings();
    aDay();
    endings();
    flatBattery();
    days();
    loosePlug();
    faults();
    answers();
    printf("test_mode_saver: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
