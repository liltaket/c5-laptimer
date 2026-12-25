// The course for the pages (common/course_board.cpp): its API and what is
// stored, and the laps of the timer's own passes over the simulated link.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#include "course_board.h"
#include "link_air.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define SAME(a, b) do { ++checks; const std::string x_ = (a), y_ = (b); if (x_ != y_) { ++fails; printf("FAIL %s:%d: \"%s\", expected \"%s\"\n", __FILE__, __LINE__, x_.c_str(), y_.c_str()); } } while (0)

using namespace course;

constexpr uint32_t kMine = 0x1A2B3C4D, kGate = 0x55AA0102;

struct Store : Board::Keep {
    std::string text;
    const char* why = nullptr;
    int saves = 0;
    int held = 0;
    bool full = false;
    void* take(size_t n) override { return full ? nullptr : (++held, malloc(n)); }
    void give(void* p) override { --held, free(p); }
    const char* save(const char* t) override {
        if (why) return why;
        ++saves, text = t;
        return nullptr;
    }
};

struct Base {
    Timer t;
    Air a;
    Store store;
    std::unique_ptr<Board> b = std::make_unique<Board>(store);
    uint32_t gateId = 0;
    explicit Base(uint16_t boot = 7) : t(boot), a(&t) { a.link.setRun(77); }
    void run(uint32_t ms) {
        for (uint32_t end = a.now + ms; a.now < end;) {
            a.run(1);
            b->follow(a.link, kMine, 4000, 60000, a.now);
            toldAtOnce();
        }
    }
    // A question that waits for news is answered whenever the tag is another one, and not else.
    std::string lastTag;
    uint32_t lastNews = 0;
    void toldAtOnce() {
        if ((tag() != lastTag) != (b->news() != lastNews)) CHECK(!"news() goes with tag()");
        lastTag = tag(), lastNews = b->news();
    }
    std::string api(const char* method, const char* path, const char* form, int want = 200, size_t cap = 16384) {
        std::string out(cap, 0);
        size_t len = 0;
        const int s = b->api(method, path, form, &out[0], cap, &len);
        ++checks;
        if (s != want) ++fails, printf("FAIL %s: %d, %s\n", form, s, out.c_str());
        CHECK(len < cap && !out[len]);
        toldAtOnce();
        out.resize(len);
        return out;
    }
    std::string course(const char* form, int want = 200) { return api("POST", "/api/course", form, want); }
    // From "laps" on, without what differs from run to run.
    std::string splits(const char* form = "") {
        const std::string s = api("GET", "/api/splits", form);
        return s.substr(s.find("\"laps\""));
    }
    std::string tag() const {
        char t[kTag];
        return b->tag(t) ? t : "";
    }
    uint32_t timerNow() const { return a.now + 50000; }   // Air's timer
    uint32_t pass(unsigned seat = 0) {
        const uint32_t ms = timerNow();
        t.station.addPass((uint8_t)seat, ms, 900);
        t.session.pass(seat, ms);
        return ms;
    }
    // At the other timer, which this base station does not follow by itself.
    void gate(uint32_t ms, uint16_t mhz = 5658) {
        Pass p;
        p.timer = kGate, p.id = ++gateId, p.ms = ms, p.mhz = mhz, p.offCm = 176;
        b->splits().passed(p);
    }
};

static std::string num(uint32_t v) { return std::to_string(v); }
static bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

static void theCourse() {
    Base b;
    SAME(b.api("GET", "/api/course", ""), "{\"ok\":true,\"rev\":1,\"max\":5,\"timers\":[]}");
    SAME(b.tag(), "");
    SAME(b.course("n=2&id0=1A2B3C4D&name0=Start&m0=120.5&id1=55aa0102&name1=Bäcken"), "{\"ok\":true,\"rev\":2}");
    SAME(b.store.text, "\"n=2&id0=1A2B3C4D&name0=Start&m0=120.5&id1=55AA0102&name1=Bäcken\"");
    const std::string two = "[{\"id\":\"1A2B3C4D\",\"name\":\"Start\",\"m\":120.5,\"heard\":null},{\"id\":\"55AA0102\",\"name\":\"Bäcken\",\"m\":null,\"heard\":null}]}";
    SAME(b.api("GET", "/api/course", ""), "{\"ok\":true,\"rev\":2,\"max\":5,\"timers\":" + two);
    CHECK(!b.tag().empty());

    // What it cannot take changes nothing.
    for (const char* bad : {"", "n=1&id0=1A2B3C4D", "n=6", "n=-1", "n=2&id0=1A2B3C4D", "n=2&id0=1A2B3C4D&id1=1A2B3C4D", "n=2&id0=x&id1=55AA0102",
                            "n=2&id1=55AA01020", "n=2&id1=00000000", "n=2&id1=55AA0102&m0=0.9", "n=2&id1=55AA0102&m0=5000.1", "n=2&id1=55AA0102&m0=12.34",
                            "n=2&id1=55AA0102&m0=-3", "n=2&id1=55AA0102&m0=12.", "n=2&id1=55AA0102&m1=1e3", "n=2&id1=55AA0102&m0=99999999999999999999",
                            "n=2&id1=55AA0102&name1=123456789012345678901", "n=2&id1=55AA0102&name1=a\"b", "n=2&id1=55AA0102&name1=a\\b"})
        b.course(bad, 400);
    b.store.why = "no room";
    SAME(b.course("n=0", 400), "{\"ok\":false,\"error\":\"no room\"}");
    b.store.why = nullptr;
    SAME(b.api("GET", "/api/course", ""), "{\"ok\":true,\"rev\":2,\"max\":5,\"timers\":" + two);
    CHECK(b.store.saves == 1);

    // Again after a restart.
    Base c;
    CHECK(c.b->restore(b.store.text.data(), b.store.text.size()));
    SAME(c.api("GET", "/api/course", ""), "{\"ok\":true,\"rev\":1,\"max\":5,\"timers\":" + two);
    Base d;
    for (const char* bad : {"", "\"", "\"n=9\"", "n=2&id1=55AA0102", "{\"n\":2}"}) CHECK(!d.b->restore(bad, strlen(bad)));
    CHECK(d.tag().empty());

    // The longest there is.
    std::string longest = "n=5";
    for (int i = 0; i < 5; ++i) {
        const std::string k = num((uint32_t)i);
        longest += "&id" + k + "=1000000" + k + "&name" + k + "=12345678901234567890&m" + k + "=5000.0";
    }
    b.course(longest.c_str());
    SAME(b.store.text, "\"" + longest + "\"");
    CHECK(b.store.text.size() + 1 <= kText && Base().b->restore(b.store.text.data(), b.store.text.size()));

    b.course("n=0");
    SAME(b.store.text, "");
    SAME(b.tag(), "");
    b.course("n=2&id1=55AA0102");   // a lap timer without a pair
    CHECK(b.api("GET", "/api/course", "").find("{\"id\":null,\"name\":\"\",\"m\":null") != std::string::npos);
}

// No memory for a course: it says so, and all else goes on.
static void noMemory() {
    Base b;
    b.run(3000);
    CHECK(!b.store.held);
    const char* const two = "n=2&id0=1A2B3C4D&id1=55AA0102";
    const std::string none = "{\"ok\":true,\"rev\":1,\"max\":5,\"timers\":[]}";
    b.store.full = true;
    SAME(b.course(two, 400), "{\"ok\":false,\"error\":\"not enough memory for a course now: the laps go on without splits\"}");
    CHECK(!b.store.saves && b.tag().empty());
    SAME(b.api("GET", "/api/course", ""), none);
    b.pass();
    b.run(5000);
    CHECK(b.a.link.passCount() == 1 && b.splits().find("\"laps\":[]") == 0);
    // What could not be stored takes none either, and keeps the one before.
    b.store.full = false;
    b.store.why = "no room";
    b.course(two, 400);
    CHECK(!b.store.held && b.tag().empty());
    b.store.why = nullptr;
    b.course(two);
    CHECK(b.store.held == 1 && !b.tag().empty());
    b.store.why = "no room";
    b.course("n=0", 400);
    CHECK(b.store.held == 1 && !b.tag().empty());
    b.store.why = nullptr;
    b.course("n=0");
    CHECK(!b.store.held && b.tag().empty());

    // None at a start: it is still stored, and said not to be in use.
    b.course(two);
    Base c;
    c.store.full = true;
    CHECK(!c.b->restore(b.store.text.data(), b.store.text.size()) && c.b->noRoom());
    SAME(c.api("GET", "/api/course", ""), "{\"ok\":true,\"rev\":1,\"max\":5,\"timers\":[],\"no_room\":true}");
    c.course(two, 400);
    // The page knows it by this: no tag, and the stored one left alone until n=0.
    CHECK(c.b->noRoom() && c.tag().empty() && !c.store.saves);
    c.store.full = false;
    c.course("n=0");
    CHECK(c.store.saves == 1 && c.store.text.empty());
    SAME(c.api("GET", "/api/course", ""), "{\"ok\":true,\"rev\":2,\"max\":5,\"timers\":[]}");
}

static void practice() {
    Base b;
    b.run(3000);
    b.course("n=2&id0=1A2B3C4D&m0=60&id1=55AA0102&m1=300");
    b.a.api("POST", "/api/cmd", "cmd=detect&mode=auto");
    b.run(3000);
    CHECK(b.t.detector.common().mode == detect::Mode::Auto);
    const uint32_t t0 = b.pass();
    b.run(1000);
    SAME(b.splits(), "\"laps\":[{\"n\":2,\"seat\":0,\"mhz\":5658,\"start\":" + num(t0) + ",\"end\":null,\"to\":null,\"from\":1,\"legs\":[{\"why\":\"flying\"},{\"why\":\"flying\"}]}],"
                     "\"next\":2,\"more\":false,\"best\":[]}");
    std::string tag = b.tag();
    b.gate(t0 + 3000);
    b.run(200);
    CHECK(b.tag() != tag);   // a page need not ask to know
    const std::string first = "{\"ms\":3000,\"sure\":true,\"mps\":20.00,\"mps_err\":0.83,\"mps_sure\":true,\"mps_board\":true}";
    CHECK(b.splits("since=2").find("\"legs\":[" + first + ",{\"why\":\"flying\"}]}]") != std::string::npos);
    b.run(18800);
    const uint32_t t1 = b.pass();
    b.run(1000);
    CHECK(t1 - t0 == 20000);
    SAME(b.splits("since=3"), "\"laps\":[{\"n\":4,\"seat\":0,\"mhz\":5658,\"start\":" + num(t0) + ",\"end\":" + num(t1) + ",\"to\":2,\"from\":1,\"legs\":[" + first +
                     ",{\"ms\":17000,\"sure\":true,\"mps\":17.65,\"mps_err\":0.15,\"mps_sure\":true,\"mps_board\":true}]},"
                     "{\"n\":5,\"seat\":0,\"mhz\":5658,\"start\":" + num(t1) + ",\"end\":null,\"to\":null,\"from\":2,\"legs\":[{\"why\":\"flying\"},{\"why\":\"flying\"}]}],"
                     "\"next\":5,\"more\":false,\"best\":[]}");
    b.b->splits().heard(kGate, t1);
    b.run(200);
    CHECK(b.splits("since=5").find("\"best\":[{\"seat\":0,\"legs\":[{\"ms\":3000,\"ms_start\":" + num(t0) + ",\"mps\":20.00,\"mps_start\":" + num(t0) + "},{\"ms\":17000,") != std::string::npos);
    CHECK(b.api("GET", "/api/course", "").find("\"heard\":" + num(t1) + "}") != std::string::npos);

    // The lap timer has told all until a while ago: not that a pass is missing before it could have.
    uint32_t ms;
    CHECK(b.b->splits().heardUpTo(0, &ms) && b.timerNow() - ms >= base::kTellMs && b.timerNow() - ms < base::kTellMs + 1500);

    // Taken out by hand on the page.
    b.run(10000);
    const uint32_t t2 = b.pass();
    b.run(500);
    CHECK(b.splits().find("\"start\":" + num(t1) + ",\"end\":" + num(t2)) != std::string::npos);
    b.api("POST", "/api/splits", ("boot=7&out=3:" + num(t1)).c_str());   // another seat's
    b.run(200);
    CHECK(b.splits().find("\"start\":" + num(t1) + ",\"end\":" + num(t2)) != std::string::npos);
    b.api("POST", "/api/splits", ("boot=7&out=0:" + num(t1) + ",3:5").c_str());
    b.run(200);
    CHECK(b.splits().find("\"start\":" + num(t0) + ",\"end\":" + num(t2)) != std::string::npos);
    CHECK(b.splits().find("\"start\":" + num(t1) + ",\"gone\":true}") != std::string::npos);
    for (const char* bad : {"", "boot=7", "boot=8&out=", "boot=7&out=0:1,", "boot=7&out=8:1", "boot=7&out=1", "boot=7&out=0:", "boot=7&out=0:4294967296", "boot=7&out=0:-1"})
        b.api("POST", "/api/splits", bad, 400);
    b.api("POST", "/api/splits", "boot=7&out=");
    b.run(200);
    CHECK(b.splits().find("\"start\":" + num(t1) + ",\"end\":" + num(t2)) != std::string::npos);

    // Another start of the timer: nothing of the one before, and numbers go on.
    b.t.station = gate::Station(gate::kDefaultNet, 8);
    b.run(5000);
    const std::string s = b.api("GET", "/api/splits", "since=0");
    CHECK(s.find("\"boot\":8,") != std::string::npos && s.find("\"laps\":[]") != std::string::npos);
}

// How far off a pass is goes by how the timer finds them, from the moment the
// base station has read it.
static void howFarOff() {
    detect::Common how;
    how.mode = detect::Mode::Auto;
    CHECK(offCm(how, 3000, 500) == 176);
    how.mode = detect::Mode::Tuned;
    CHECK(!offCm(how, 3000, 500));
    how.mode = detect::Mode::Manual;
    CHECK(!offCm(how, 1000, 900));   // as it is from the start
    how.drop = 640;
    CHECK(offCm(how, 1540, 900) == 280 && !offCm(how, 1541, 900));
    how.drop = 639;
    CHECK(!offCm(how, 1540, 900));

    Base b;
    b.course("n=2&id0=1A2B3C4D&m0=60&id1=55AA0102");
    b.t.detector.setMode(detect::Mode::Auto);
    while (!b.a.link.slots() && b.a.now < 20000) b.run(1);
    CHECK(!b.a.link.detect());
    const uint32_t t0 = b.pass();   // here before the detection is read
    bool unknown = false;
    for (int i = 0; i < 60; ++i) b.run(100), b.gateId = 0, b.gate(t0 + 3000), unknown |= b.splits().find("\"mps_err\":null,\"mps_sure\":false,\"mps_board\":false}") != std::string::npos;
    CHECK(unknown);
    CHECK(b.splits().find("\"start\":" + num(t0) + ",\"end\":null,\"to\":null,\"from\":1,\"legs\":[{\"ms\":3000,\"sure\":true,\"mps\":20.00,\"mps_err\":0.83,\"mps_sure\":true") != std::string::npos);

    // Found another way from now on: the lap before keeps what it had, one
    // that was told while nobody knew has none, and the next has the new one.
    b.run(4000);
    const uint32_t t1 = b.pass();
    b.run(3000);
    b.gate(t1 + 3000);
    auto speed = [&](uint32_t start) {
        const std::string s = b.splits();
        const size_t at = s.find("\"start\":" + num(start)), err = s.find("\"mps_err\":", at);
        return at == std::string::npos ? std::string() : s.substr(err + 10, s.find(',', err) - err - 10);
    };
    SAME(speed(t1), "0.83");
    b.run(4000);
    CHECK(b.t.detector.setDrop(640));
    b.t.detector.setMode(detect::Mode::Manual);
    for (int i = 0; i < 5000 && b.a.link.detect(); ++i) b.run(1);
    CHECK(!b.a.link.detect());
    const uint32_t t2 = b.pass();
    b.run(3000);
    b.gate(t2 + 3000);
    b.run(5000);
    SAME(speed(t1), "0.83");
    SAME(speed(t2), "null");
    const uint32_t t3 = b.pass();
    b.run(3000);
    b.gate(t3 + 3000);
    b.run(3000);
    SAME(speed(t3), "1.10");
    // Told again for another timer order: what is not known stays so.
    b.course("n=3&id0=1A2B3C4D&m0=60&id1=55AA0102&id2=55AA0103");
    b.run(200);
    for (uint32_t t : {t1, t2, t3}) b.gate(t + 3000);
    SAME(speed(t1), "null");
    SAME(speed(t2), "null");
    SAME(speed(t3), "1.10");

    // Nor can it be told from another threshold than it was found with.
    b.a.api("POST", "/api/cmd", "cmd=slot&seat=0&on=1&mhz=5658&t=2000");
    b.run(4000);
    CHECK(b.a.link.slots() && b.a.link.slots()[0].threshold == 2000);
    SAME(speed(t3), "1.10");
    b.course("n=2&id0=1A2B3C4D&m0=60&id1=55AA0102");
    b.run(200);
    b.gate(t3 + 3000);
    SAME(speed(t3), "null");
}

// In a round its own rules, and no lap over its start or end.
static void rounds() {
    Base b;
    b.course("n=2&id0=1A2B3C4D&id1=55AA0102");
    b.run(3000);
    racelogic::Format f;
    f.laps = 2, f.holeshot = false, f.minLapDs = 60;
    CHECK(b.t.session.setFormat(f));
    b.pass();
    b.run(2000);
    const uint32_t start = b.timerNow() + 2000;
    CHECK(b.t.session.start(b.timerNow(), 2000));
    b.run(7000);
    b.pass();   // 5 s after the start: too soon
    b.run(2000);
    const uint32_t gateMs = b.timerNow();
    b.gate(gateMs);
    b.run(6000);
    const uint32_t t1 = b.pass();
    b.run(5000);
    b.pass();   // under the round's shortest, over the page's
    b.run(5000);
    const uint32_t t2 = b.pass();
    b.run(3000);
    CHECK(b.t.session.state() != racelogic::State::Running || (b.t.session.stop(b.timerNow()), true));
    b.run(4000);
    const uint32_t t3 = b.pass();
    b.run(3000);
    const std::string s = b.splits();
    CHECK(s.find("\"start\":" + num(start) + ",\"end\":" + num(t1) + ",\"to\":3,\"from\":null,\"legs\":[{\"why\":\"start\"},{\"ms\":" + num(t1 - gateMs) + ",\"sure\":true}]}") != std::string::npos);
    CHECK(s.find("\"start\":" + num(t1) + ",\"end\":" + num(t2)) != std::string::npos);
    CHECK(s.find("\"end\":" + num(t3)) == std::string::npos);   // the round was over
    CHECK(s.find("\"start\":" + num(t3) + ",\"end\":null") != std::string::npos);
}

// The pass right after a start is here before the round is read, and is taken
// for a practice lap until then.
static void roundReadLate() {
    Base b;
    b.course("n=2&id0=1A2B3C4D&id1=55AA0102");
    b.run(3000);
    const uint32_t t0 = b.pass();
    b.run(5000);
    CHECK(b.t.session.start(b.timerNow(), 0));
    b.run(10);
    const uint32_t t1 = b.pass();
    const std::string lap = "\"start\":" + num(t0) + ",\"end\":" + num(t1);
    bool was = false;
    for (int i = 0; i < 30; ++i) b.run(100), was |= b.splits().find(lap) != std::string::npos;
    CHECK(was && b.splits().find(lap) == std::string::npos);
    CHECK(b.splits().find("\"start\":" + num(t1) + ",\"end\":null") != std::string::npos);
}

// Another channel on the seat changes no lap flown before it, also when the
// passes are told again.
static void channelsKept() {
    Base b;
    const char* const course = "n=2&id0=1A2B3C4D&id1=55AA0102";
    b.course(course);
    b.run(3000);
    std::vector<uint32_t> gates;
    for (int i = 0; i < 2; ++i) b.pass(), b.run(5000), gates.push_back(b.timerNow()), b.gate(gates.back()), b.run(15000);
    const uint32_t last = b.pass();
    b.run(3000);
    b.b->splits().heard(kGate, last);
    const auto over = [&] {   // the two laps, without their numbers
        std::string s = b.splits(), all;
        for (size_t at = 0; (at = s.find("\"seat\"", at)) != std::string::npos; ++at) {
            const std::string lap = s.substr(at, s.find("]}", at) - at);
            if (lap.find("\"to\":null") == std::string::npos) all += lap + "|";
        }
        return all;
    };
    const std::string was = over();
    CHECK(was.find("\"mhz\":5658") != std::string::npos && was.find("why") == std::string::npos && was.find("\"ms\":5000") != std::string::npos);
    b.a.api("POST", "/api/cmd", "cmd=slot&seat=0&on=1&mhz=5800&t=900");
    b.run(4000);
    CHECK(b.a.link.slots() && b.a.link.slots()[0].mhz == 5800);
    b.course("n=2&id0=1A2B3C4D&id1=55AA0103");
    b.run(300);
    b.course(course);
    b.run(300);
    b.gateId = 0;
    for (uint32_t ms : gates) b.gate(ms);
    b.b->splits().heard(kGate, last);
    b.run(300);
    SAME(over(), was);
}

// The channel and the way passes are found changed at the timer at once, and
// both are read before the laps are made again: no pass keeps the old channel.
static void bothAtOnce() {
    unsigned both = 0;
    for (uint32_t phase = 0; phase < 20; ++phase) {
        Base b;
        b.course("n=2&id0=1A2B3C4D&id1=55AA0102");
        b.run(3000 + phase * 7);
        const auto follow = [&](uint32_t later) { b.b->follow(b.a.link, kMine, 4000, 60000, b.a.now + later); };
        const uint32_t before = b.a.link.channelsFound();
        const uint32_t t0 = b.pass();
        b.t.state.slots[0].mhz = 5800;
        b.t.detector.setMode(detect::Mode::Auto);
        for (int i = 0; i < 100 && !b.a.link.passCount(); ++i) b.a.run(1);
        follow(kFollowMs);
        const bool known = b.a.link.detect();   // told with it, on the old channel
        b.pass(1);
        for (int i = 0; i < 100 && (b.a.link.passCount() < 2 || b.a.link.detect()); ++i) b.a.run(1);
        both += known && !b.a.link.detect() && b.a.link.channelsFound() == before;
        follow(2 * kFollowMs);
        b.a.run(3000);
        CHECK(b.a.link.detect() && b.a.link.pass(1) && !b.a.link.pass(1)->mhz);
        b.run(200);
        CHECK(b.splits().find("\"mhz\":0,\"start\":" + num(t0) + ",") != std::string::npos);
    }
    CHECK(both);
}

// A channel and the detection changed at once, right after a pass: a lap from
// before keeps how far off its speed may be. With another seat's pass, too.
static void channelWhileUnknown() {
    for (uint32_t phase = 0; phase < 80; ++phase) {
        Base b;
        b.course("n=2&id0=1A2B3C4D&m0=60&id1=55AA0102");
        b.t.detector.setMode(detect::Mode::Auto);
        b.run(4000 + phase / 2 * 7);
        const uint32_t t0 = b.pass();
        b.run(3000);
        b.gate(t0 + 3000);
        b.run(9000);
        b.pass();   // the lap is flown
        b.run(9000);
        const std::string lap = "\"start\":" + num(t0) + ",", sure = "\"mps_err\":0.83,";
        CHECK(b.splits().find(sure, b.splits().find(lap)) != std::string::npos);
        const unsigned had = b.a.link.passCount();
        b.pass();
        b.t.state.slots[0].mhz = 5800;
        b.a.api("POST", "/api/cmd", "cmd=detect&sens=700");
        for (int i = 0; i < 400 && b.a.link.passCount() == had; ++i) b.run(1);
        if (phase % 2) b.pass(1);
        b.run(4000);
        CHECK(b.a.link.detect() && b.splits().find(sure, b.splits().find(lap)) != std::string::npos);
    }
}

// A course that is set after the laps were flown, and passes from while the
// base station was away.
static void afterwards() {
    Base b;
    // No timer, or one that is not paired: as the other answers say it.
    CHECK(b.api("GET", "/api/splits", "").find("\"timer_id\":null,") != std::string::npos);
    CHECK(b.api("POST", "/api/splits", "boot=7&out=&timer=1A2B3C4D", 400).find("\"timer_id\":null}") != std::string::npos);
    const uint32_t t0 = b.pass();   // nobody can tell on which channel
    b.run(20000);
    const uint32_t t1 = b.pass();
    b.run(3000);
    SAME(b.api("GET", "/api/splits", "").substr(0, 30), "{\"ok\":true,\"run\":77,\"boot\":7,\"");
    CHECK(b.splits().find("\"laps\":[]") == 0);
    b.course("n=2&id0=1A2B3C4D&id1=55AA0102");
    b.run(200);
    CHECK(b.splits().find("\"mhz\":0,\"start\":" + num(t0) + ",\"end\":" + num(t1) + ",\"to\":2,\"from\":1,\"legs\":[{\"why\":\"unknown\"},{\"why\":\"unknown\"}]}") != std::string::npos);
    // Another timer on the course: the lap timer's are there again at once.
    b.course("n=2&id0=1A2B3C4D&id1=55AA0103");
    b.run(200);
    CHECK(b.splits().find("\"start\":" + num(t0) + ",\"end\":" + num(t1)) != std::string::npos);
    // The one in use is another than the course's: none of its passes count.
    b.course("n=2&id0=1A2B3C4E&id1=55AA0103");
    b.run(200);
    CHECK(b.splits().find("\"laps\":[]") == 0);
}

// Everything at its largest, in parts.
static void large() {
    Base b;
    b.run(1000);
    std::string form = "n=5&id0=1A2B3C4D&m0=500";
    for (int i = 1; i < 5; ++i) form += "&id" + num((uint32_t)i) + "=1000000" + num((uint32_t)i) + "&m" + num((uint32_t)i) + "=500";
    b.course(form.c_str());
    b.b->follow(b.a.link, kMine, 1, 60000, b.a.now + 1000);
    uint32_t id = 0;
    for (unsigned l = 0; l < 6; ++l)
        for (unsigned seat = 0; seat < 8; ++seat)
            for (unsigned k = 0; k < 5; ++k) {
                Pass p;
                p.timer = k ? 0x10000000 + k : kMine, p.id = ++id, p.offCm = 176, p.seat = (uint8_t)seat, p.mhz = (uint16_t)(5600 + seat);
                p.ms = 2000000000u + l * 50000 + k * 10000 + seat;
                b.b->splits().passed(p);
            }
    for (unsigned k = 0; k < 5; ++k) b.b->splits().heard(k ? 0x10000000 + k : kMine, 2000300000u);
    unsigned laps = 0, asked = 0;
    std::string since = "since=0";
    for (bool more = true; more && asked < 20; ++asked) {
        const std::string s = b.api("GET", "/api/splits", since.c_str());
        for (size_t at = 0; (at = s.find("{\"n\":", at)) != std::string::npos; ++at) ++laps;
        CHECK(s.find("\"best\":[{\"seat\":0,") != std::string::npos && s.find("{\"seat\":7,\"legs\"") != std::string::npos);
        more = s.find("\"more\":true") != std::string::npos;
        const size_t at = s.find("\"next\":") + 7;
        since = "since=" + s.substr(at, s.find(',', at) - at);
    }
    CHECK(laps == 48 && asked > 1 && asked < 5);
    CHECK(b.api("GET", "/api/splits", since.c_str()).find("\"laps\":[],") != std::string::npos);
    b.api("GET", "/api/splits", "", 500, 300);   // too little room says so
}

// The other timer by its own link: its clock, its passes, all it has told.
static void theOther() {
    Base x;
    x.course("n=2&id0=1A2B3C4D&m0=100&id1=0000BEEF&m1=50");
    Timer u(90);
    Air a(&u);
    a.link.setRun(78);
    a.now = x.a.now, a.clockMs = 7654321;
    auto run = [&](uint32_t ms) {
        while (ms--) {
            x.run(1), a.run(1);
            x.b->followOther(a.link, 0xBEEF, x.a.now);
        }
    };
    run(4000);
    auto gate = [&] { u.station.addPass(2, a.now + a.clockMs, 900); };
    u.state.slots[2] = {true, 5658, 1000};   // another seat than at the lap timer
    u.state.seatsOn = 5;
    run(4000);
    x.pass(), run(6000);
    CHECK(has(x.splits(), "\"why\":\"flying\""));
    gate(), run(5000);
    x.pass(), run(1000);
    // The times of the laps' first stretches, known to a few ms: the clocks are
    // compared over the air.
    const auto first = [&](std::vector<int> want) {
        const std::string s = x.splits();
        size_t at = 0, end = s.find("\"best\"");
        for (int w : want) {
            at = s.find("\"legs\":[{\"ms\":", at + 1);
            CHECK(at < end && abs(atoi(s.c_str() + at + 14) - w) <= 8);
        }
        CHECK(s.find("\"legs\":[{\"ms\":", at + 1) >= end);
    };
    first({6000});
    // Not flown past there: known once it has told so much.
    run(5000);
    x.pass(), run(500);
    CHECK(has(x.splits("since=1"), "\"why\":\"waiting\""));
    run(base::kTellMs + 2000);
    CHECK(has(x.splits("since=1"), "\"why\":\"none\""));
    // It starts again: another clock, the laps before stay.
    u.station = gate::Station(gate::kDefaultNet, 91);
    a.clockMs = 500;
    run(6000);
    x.pass(), run(5000);
    gate(), run(7000);
    x.pass(), run(6000);
    first({6000, 5000});
    // Another channel on its seat, and its passes told again: they were flown on
    // the one from before. Those before its start are not told any more.
    a.api("POST", "/api/cmd", "cmd=slot&seat=2&on=1&mhz=5800&t=1000");
    run(6000);
    CHECK(a.link.slots() && a.link.slots()[2].mhz == 5800);
    x.course("n=2&id0=1A2B3C4D&id1=55AA0103"), run(300);
    x.course("n=2&id0=1A2B3C4D&m0=100&id1=0000BEEF&m1=50"), run(6000);
    first({5000});
    // One that is not on the course is nobody's.
    const std::string before = x.splits();
    x.b->followOther(a.link, 0xABCD, x.a.now);
    SAME(x.splits(), before);
}

int main() {
    theCourse();
    noMemory();
    practice();
    howFarOff();
    rounds();
    roundReadLate();
    channelsKept();
    bothAtOnce();
    channelWhileUnknown();
    afterwards();
    large();
    theOther();
    printf("test_course: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
