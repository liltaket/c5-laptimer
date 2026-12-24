// The base station as a simulator's game controller, without its radio and
// USB: the frames between the boards, the controller's reports and times,
// the mode's way over a restart, what a request may do, and the answer.
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <type_traits>

#include "sim_mode.h"
#include "sim_talk.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint32_t seed = 7;
static uint32_t rnd() {
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed;
}

static bool same(const elrs::Counts& a, const elrs::Counts& b) {
    return a.expected == b.expected && a.received == b.received && a.gaps == b.gaps && a.longestGap == b.longestGap &&
           a.timesLost == b.timesLost && a.syncs == b.syncs && a.failed == b.failed;
}

static void testFrames() {
    sim::Follow f, f2;
    f.id = 200, f.rate = 29;
    for (uint8_t i = 0; i < 6; ++i) f.uid[i] = (uint8_t)(0xA0 + i);
    uint8_t d[64];
    CHECK(sim::encodeFollow(f, d) == sim::kFollowBytes);
    CHECK(sim::decodeFollow(d, sim::kFollowBytes, &f2) && f2.id == 200 && f2.rate == 29 && !memcmp(f2.uid, f.uid, 6));
    CHECK(!sim::decodeFollow(d, sim::kFollowBytes - 1, &f2));
    d[0] = 0;
    CHECK(!sim::decodeFollow(d, sim::kFollowBytes, &f2));

    sim::Status s, s2;
    s.id = 9, s.radio = sim::Radio::On, s.state = elrs::State::OtherRate;
    s.otherRate = 36, s.switches = 1, s.silentEvery = 128, s.ppm = -73;
    s.counts.expected = 0xFEDCBA98, s.counts.received = 0x12345678, s.counts.gaps = 3, s.counts.longestGap = 70000;
    s.counts.timesLost = 4, s.counts.syncs = 5, s.counts.failed = 6;
    CHECK(sim::encodeStatus(s, d) == sim::kStatusBytes);
    CHECK(sim::decodeStatus(d, sim::kStatusBytes, &s2));
    CHECK(s2.id == 9 && s2.radio == s.radio && s2.state == s.state && s2.otherRate == 36 && s2.switches == 1);
    CHECK(s2.silentEvery == 128 && s2.ppm == -73 && same(s.counts, s2.counts));
    CHECK(!sim::decodeStatus(d, sim::kStatusBytes + 1, &s2));
    d[2] = 5;
    CHECK(!sim::decodeStatus(d, sim::kStatusBytes, &s2));

    // Stick packets through the framing both boards use, any content.
    modem::Parser parser;
    for (int round = 0; round < 2000; ++round) {
        sim::Sticks a, b;
        for (uint8_t& c : a.content) c = (uint8_t)rnd();
        a.counter = (uint8_t)rnd();
        a.switches = round & 1;
        a.heldUs = rnd() % 1500;
        CHECK(sim::encodeSticks(a, d) == sim::kSticksBytes);
        uint8_t frame[32];
        size_t n = modem::encode(sim::kSticks, d, sim::kSticksBytes, frame, sizeof frame);
        CHECK(n == sim::kSticksFrame);
        int frames = 0;
        for (size_t i = 0; i < n; ++i) frames += parser.feed(frame[i], (uint32_t)round);
        CHECK(frames == 1 && parser.type() == sim::kSticks);
        CHECK(sim::decodeSticks(parser.data(), parser.size(), &b));
        CHECK(b.counter == a.counter && b.switches == a.switches && b.heldUs == (a.heldUs < 1020 ? a.heldUs / 4 * 4 : 1020));
        // The channels are the packet's, whatever its bit 6 of byte 6 was.
        uint16_t ca[elrs::kControls] = {}, cb[elrs::kControls] = {};
        elrs::readSticks(a.content, a.counter, a.switches, ca);
        elrs::readSticks(b.content, b.counter, b.switches, cb);
        CHECK(!memcmp(ca, cb, sizeof ca));
    }
    CHECK(sim::wireUs(sim::kSticksFrame, modem::kBaud) == 285 && sim::wireUs(sim::kSticksFrame, sim::kFastBaud) == 60);

    for (uint32_t baud : sim::kSpeeds) {
        uint32_t got = 0;
        CHECK(sim::encodeSpeed(baud, d) == sim::kSpeedBytes && sim::decodeSpeed(d, sim::kSpeedBytes, &got) && got == baud);
        CHECK(!sim::decodeSpeed(d, sim::kSpeedBytes - 1, &got));
        for (int bit = 0; bit < 32; ++bit) {
            d[bit / 8] ^= (uint8_t)(1 << bit % 8);
            CHECK(!sim::decodeSpeed(d, sim::kSpeedBytes, &got));
            d[bit / 8] ^= (uint8_t)(1 << bit % 8);
        }
    }
}

// What the talk writes, as "type@baud " for each frame, and its speeds.
struct Wire : sim::Talk::Line {
    std::string said;
    uint32_t baud = modem::kBaud;
    uint8_t last[32] = {};
    modem::Parser parser;
    void write(const uint8_t* frame, size_t n) override {
        for (size_t i = 0; i < n; ++i)
            if (parser.feed(frame[i], 0)) {
                char t[24];
                snprintf(t, sizeof t, "%02x@%u ", parser.type(), baud / 1000);
                said += t;
                memcpy(last, parser.data(), parser.size() < sizeof last ? parser.size() : sizeof last);
            }
    }
    void speed(uint32_t b) override { baud = b; }
    std::string take() {
        std::string s = said;
        said.clear();
        return s;
    }
};

static void testTalk() {
    Wire w;
    sim::Talk talk(w);
    uint8_t speed[sim::kSpeedBytes], status[sim::kStatusBytes];
    sim::encodeSpeed(sim::kFastBaud, speed);
    sim::Follow f;
    f.id = 5, f.rate = 29;
    sim::Status s;
    s.id = 5;
    sim::encodeStatus(s, status);
    auto echo = [&](uint32_t ms) { talk.heard(sim::kSpeedIs, speed, sizeof speed, ms); };
    auto taken = [&](uint32_t ms) { talk.heard(sim::kStatus, status, sizeof status, ms); };

    // A board that answers: the order and the speed at once, then only the
    // speed again to keep it.
    uint32_t t = 0xFFFFFFFFu - 150;   // the clock wraps
    talk.begin(f, t);
    CHECK(w.take() == "10@420 12@420 " && w.baud == sim::kFastBaud && !talk.taken());
    echo(t + 20), taken(t + 20);
    CHECK(talk.taken() && talk.baud() == sim::kFastBaud);
    unsigned kept = 0;
    for (uint32_t ms = 20; ms < 5000; ms += 10) {
        if (ms % 200 == 0) taken(t + ms);
        talk.tick(t + ms);
        std::string said = w.take();
        CHECK(said.empty() || said == "12@2000 ");
        kept += !said.empty();
    }
    CHECK(kept == 49 && w.baud == sim::kFastBaud);
    // Another pilot: at the speed there is, again until a status names it.
    t += 5000;
    f.id = 6;
    talk.order(f, t);
    CHECK(w.take() == "10@2000 " && !talk.taken() && w.last[0] == 6);
    taken(t + 5);
    CHECK(!talk.taken());
    talk.tick(t + 100);
    CHECK(w.take().find("10@2000 ") != std::string::npos);
    s.id = 6;
    sim::encodeStatus(s, status);
    taken(t + 110);
    CHECK(talk.taken());
    // It restarts: silent at the new speed, so all from the start at the old.
    for (uint32_t ms = 120; ms < 600; ms += 10) talk.tick(t + ms);
    CHECK(talk.baud() == sim::kFastBaud && talk.taken());
    w.take();
    talk.tick(t + 610);
    CHECK(w.take() == "10@420 12@420 " && !talk.taken());
    echo(t + 630), taken(t + 630);
    // Off: the modem's settings at the speed there is, then the old one.
    talk.end(modem::Radio());
    CHECK(w.take() == "03@2000 " && w.baud == modem::kBaud && !talk.taken());

    // One that knows no other speed is flown at modem::kBaud.
    t += 10000;
    talk.begin(f, t);
    std::string all;
    for (uint32_t ms = 0; ms < 1000; ms += 5) {
        if (w.baud == modem::kBaud) taken(t + ms);
        talk.tick(t + ms);
    }
    all = w.take();
    CHECK(w.baud == modem::kBaud && talk.taken());
    unsigned asked = 0;
    for (size_t at = 0; (at = all.find("12@420", at)) != std::string::npos; ++at) ++asked;
    CHECK(asked == sim::kSpeedTries && all.find("@2000") == std::string::npos);
    // The board says that it has started: the order at once again.
    talk.heard(modem::kInfo, nullptr, 0, t + 1000);
    CHECK(!talk.taken());
    talk.tick(t + 1000);
    CHECK(w.take().substr(0, 7) == "10@420 ");

    // Frames that come in broken at the faster speed end it, and for good;
    // a few now and then do not.
    t += 10000;
    talk.begin(f, t);
    echo(t + 10), taken(t + 10);
    uint32_t bad = 1000;   // from before
    for (uint32_t ms = 10; ms < 20000; ms += 10) {
        if (ms % 200 == 0) ++bad, taken(t + ms);
        talk.broken(bad, t + ms);
        talk.tick(t + ms);
    }
    CHECK(talk.baud() == sim::kFastBaud);
    w.take();
    t += 20000;
    for (uint32_t ms = 0; ms < 200 && talk.baud() != modem::kBaud; ms += 10) talk.broken(++bad, t + ms);
    CHECK(talk.baud() == modem::kBaud && w.take() == "12@2000 " && w.baud == modem::kBaud && talk.taken());
    sim::encodeSpeed(modem::kBaud, speed);
    echo(t + 200);
    f.id = 7;
    talk.order(f, t + 210);
    CHECK(w.take() == "10@420 ");
}

static void testReport() {
    uint16_t c[elrs::kControls] = {172, 1811, 992, 0, 191, 1792, 2047, 992, 191, 992, 993, 1792};
    sim::Report r = sim::reportOf(c);
    CHECK(r.axis[0] == 0 && r.axis[1] == 65535 && r.axis[2] > 32700 && r.axis[2] < 32850 && r.axis[3] == 0);
    CHECK(r.axis[4] == 760 && r.axis[5] == 64775 && r.axis[6] == 65535);
    CHECK(r.buttons == 0xC6);
    // Each stick step is another value.
    for (unsigned v = 173; v <= 1811; ++v) {
        c[0] = (uint16_t)v, c[1] = (uint16_t)(v - 1);
        r = sim::reportOf(c);
        CHECK(r.axis[0] > r.axis[1]);
    }
    // The descriptor tells of just the bytes that a report has.
    unsigned size = 0, count = 0, bits = 0, open = 0;
    for (size_t i = 0; i < sim::kReportDescriptorBytes;) {
        uint8_t item = sim::kReportDescriptor[i], n = item & 3;
        if (n == 3) n = 4;
        uint8_t first = n ? sim::kReportDescriptor[i + 1] : 0;
        switch (item & 0xFC) {
        case 0x74: size = first; break;
        case 0x94: count = first; break;
        case 0x80: bits += size * count; break;
        case 0xA0: ++open; break;
        case 0xC0: --open; break;
        }
        i += 1u + n;
        CHECK(i <= sim::kReportDescriptorBytes);
    }
    CHECK(bits == 8 * sizeof(sim::Report) && sizeof(sim::Report) == 17 && open == 0);
}

static sim::Sticks sticks(uint8_t armed, uint32_t heldUs = 100) {
    sim::Sticks s;
    s.content[5] = (uint8_t)(armed << 7);
    s.heldUs = heldUs;
    return s;
}

// Every number and bucket of them.
static bool sameTimes(const sim::Pad& a, const sim::Pad& b) {
    static_assert(std::has_unique_object_representations_v<sim::Times>, "no padding, so the bytes are the numbers");
    return !memcmp(&a.times(), &b.times(), sizeof(sim::Times));
}

// The sticks in the middle, the throttle at its bottom, every switch off.
static bool atRest(const sim::Report& r) {
    bool ok = r.axis[2] == 0 && r.buttons == 0;
    for (int i : {0, 1, 3}) ok = ok && r.axis[i] > 32700 && r.axis[i] < 32850;
    for (int i = 4; i < 8; ++i) ok = ok && r.axis[i] < 1000;
    return ok;
}

static void testPad() {
    sim::Pad pad;
    sim::Report r;
    // Before the first packet it rests, and says so once: that is no packet.
    CHECK(pad.resting() && pad.take(&r, 0) && atRest(r) && !pad.take(&r, 0) && !pad.fetched(10));
    pad.again();   // another computer
    CHECK(pad.take(&r, 0) && atRest(r));

    const uint32_t t = 0xFFFFFFFFu - 1000;   // the clock wraps
    pad.packet(sticks(1), t, 285);
    CHECK(!pad.resting());
    CHECK(pad.take(&r, t + 50) && r.axis[0] == 0 && r.buttons == 1);
    CHECK(!pad.take(&r, t + 60));   // once
    // Two more before the computer fetched it: only the newest goes out.
    pad.packet(sticks(1), t + 2000, 285);
    pad.packet(sticks(0), t + 4000, 285);
    CHECK(pad.fetched(t + 4100));
    CHECK(pad.replaced() == 1 && pad.take(&r, t + 4110) && r.buttons == 0);
    pad.fetched(t + 4400);
    CHECK(!pad.fetched(t + 9000));   // of nothing
    CHECK(pad.packets() == 3 && pad.times().held.count() == 3 && pad.times().total.count() == 2);
    CHECK(pad.times().toUsb.largest() == 110 && pad.times().toUsb.mean() == 80);
    CHECK(pad.times().toComputer.largest() == 4050 && pad.times().total.largest() == 100 + 285 + 4100);
    // USB did not take it: it waits on, and a newer one still replaces it.
    pad.packet(sticks(1), t + 10000, 285);
    CHECK(pad.take(&r, t + 10010));
    pad.refused();
    pad.fetched(t + 10020);
    CHECK(pad.times().total.count() == 2);
    CHECK(pad.take(&r, t + 10030) && r.buttons == 1);
    // New numbers: the report on its way is not in them, the sticks stay.
    pad.resetTimes();
    pad.fetched(t + 10040);
    CHECK(pad.times().total.count() == 0 && pad.packets() == 0 && pad.replaced() == 0 && !pad.resting() && pad.report().buttons == 1);
    // No packet for a while, and then for too long: to rest, once.
    pad.tick(t + 10000 + sim::kRestMs * 1000 - 1);
    CHECK(!pad.resting() && !pad.take(&r, t + 109000));
    pad.tick(t + 10000 + sim::kRestMs * 1000);
    CHECK(pad.resting() && atRest(pad.report()) && pad.take(&r, t + 110010) && atRest(r));
    CHECK(!pad.fetched(t + 110020));
    pad.tick(t + 300000);
    pad.rest();
    CHECK(!pad.take(&r, t + 300010) && pad.times().total.count() == 0);
    // It ends the wait of a packet's report, which is then no lost packet.
    pad.packet(sticks(1), t + 400000, 285);
    pad.rest();
    CHECK(pad.take(&r, t + 400010) && atRest(r) && !pad.fetched(t + 400020));
    // The next packet flies on, also when the rest was not fetched yet.
    pad.packet(sticks(1), t + 500000, 285);
    pad.rest();
    pad.packet(sticks(1), t + 502000, 285);
    CHECK(pad.replaced() == 0 && pad.take(&r, t + 502010) && r.buttons == 1 && pad.fetched(t + 502020));
    pad.resetTimes();
    const sim::Pad fresh;
    CHECK(sameTimes(pad, fresh));

    // Another pilot, with one report on its way and one waiting: all as new.
    pad.packet(sticks(1), t + 12000, 285);
    CHECK(pad.take(&r, t + 12010));
    pad.fetched(t + 12300);
    pad.packet(sticks(1), t + 14000, 285);
    CHECK(pad.take(&r, t + 14010));
    pad.packet(sticks(1), t + 16000, 285);
    pad.packet(sticks(1), t + 18000, 285);
    CHECK(pad.replaced() == 1 && !sameTimes(pad, fresh));
    pad.restart();
    CHECK(pad.resting() && pad.packets() == 0 && pad.replaced() == 0);
    CHECK(!memcmp(pad.channels(), fresh.channels(), elrs::kControls * sizeof *fresh.channels()));
    pad.fetched(t + 18100);
    CHECK(pad.take(&r, t + 18110) && atRest(r) && sameTimes(pad, fresh));
}

static void testDelays() {
    sim::Delays d;
    CHECK(d.count() == 0 && d.mean() == 0 && d.percentile99() == 0);
    for (uint32_t i = 1; i <= 1000; ++i) d.add(i);
    CHECK(d.count() == 1000 && d.mean() == 501 && d.largest() == 1000);
    CHECK(d.percentile99() >= 990 && d.percentile99() <= 1000);
    // One in a hundred does not show in it, two do.
    sim::Delays e;
    for (int i = 0; i < 990; ++i) e.add(200);
    for (int i = 0; i < 10; ++i) e.add(5000);
    CHECK(e.percentile99() >= 200 && e.percentile99() <= 225);
    for (int i = 0; i < 10; ++i) e.add(5000);
    CHECK(e.percentile99() == 5000);
    // Any one size: never under it, an eighth over it at most.
    for (uint32_t us = 0; us < 61440; us += 1 + us / 50) {
        sim::Delays one;
        one.add(us + us / 3);   // the largest, out of the way
        for (int i = 0; i < 400; ++i) one.add(us);
        CHECK(one.percentile99() >= us && one.percentile99() <= us + us / 8);
    }
    sim::Delays far;
    far.add(5000000);
    CHECK(far.percentile99() == 5000000);
}

static void testKept() {
    using sim::Start;
    sim::Choice c{}, got{};
    strcpy(c.pilot, "p7");
    c.rate = 29;
    sim::Kept ram, first;
    auto start = [&](bool powerCut = false) { return got = sim::Choice(), sim::atStart(&ram, powerCut, &got); };
    auto ours = [&] { return !strcmp(got.pilot, "p7") && got.rate == 29; };
    // The first time: a restart of ours, which is none too many.
    sim::keep(&ram, c, true);
    first = ram;
    CHECK(start() == Start::Planned && ours() && !sim::timesBack(ram));
    // From then on it comes back from any other, but not from a power cut.
    CHECK(start() == Start::Back && ours() && sim::timesBack(ram) == 1);
    CHECK(start(true) == Start::Normal && !got.pilot[0] && start() == Start::Normal);
    // Now and then: for ever. Without a minute between them: three times.
    sim::keep(&ram, c, false);
    for (unsigned i = 1; i <= 300; ++i) {
        CHECK(start() == Start::Back && ours() && sim::timesBack(ram) == i);
        if (i % sim::kInARowMost == 0) sim::steady(&ram);
    }
    for (unsigned i = 0; i < sim::kInARowMost; ++i) CHECK(start() == Start::Back);
    CHECK(start() == Start::GivenUp && !got.pilot[0] && start() == Start::Normal && !sim::timesBack(ram));
    // Ended by somebody; and what comes later does not bring it back.
    sim::keep(&ram, c, false);
    sim::forget(&ram);
    sim::steady(&ram);
    CHECK(start() == Start::Normal);
    // The count of them all stops at its end.
    sim::keep(&ram, c, false);
    for (unsigned i = 0; i < 70000; ++i) {
        CHECK(start() == Start::Back);
        sim::steady(&ram);
    }
    CHECK(sim::timesBack(ram) == 0xFFFF);
    // Any wrong bit gives the normal mode, and is wiped as well.
    for (size_t bit = 0; bit < 8 * sizeof ram; ++bit) {
        const size_t at = bit / 8;
        if ((at >= offsetof(sim::Kept, choice) + sizeof ram.choice && at < offsetof(sim::Kept, planned)) ||
            (at > offsetof(sim::Kept, inARow) && at < offsetof(sim::Kept, back)) ||
            (at >= offsetof(sim::Kept, back) + sizeof ram.back && at < offsetof(sim::Kept, check)))
            continue;   // of no field
        sim::keep(&ram, c, false);
        reinterpret_cast<unsigned char*>(&ram)[at] ^= (unsigned char)(1 << bit % 8);
        CHECK(start() == Start::Normal && start() == Start::Normal);
    }
    // What RAM holds after power-on.
    for (int fill : {0x00, 0xFF, 0xA5}) {
        memset(static_cast<void*>(&ram), fill, sizeof ram);
        CHECK(start() == Start::Normal);
    }
    for (int i = 0; i < 100000; ++i) {
        for (size_t b = 0; b < sizeof ram; ++b) reinterpret_cast<unsigned char*>(&ram)[b] = (unsigned char)rnd();
        if (i & 1) ram.magic = first.magic;   // even with the right magic
        if (start() != Start::Normal) CHECK(false);
    }
    // A name without an end is refused even with its check right.
    memset(c.pilot, 'x', sizeof c.pilot);
    sim::keep(&ram, c, false);
    CHECK(start() == Start::Normal);
}

static bool has(const char* text, const char* part) { return text && strstr(text, part); }

static goggles::Settings pilots() {
    goggles::Settings s;
    strcpy(s.pilots[2].id, "ann");
    for (uint8_t i = 0; i < 6; ++i) s.pilots[2].uid.b[i] = (uint8_t)(0xD0 + 2 * i);
    return s;
}

static void testRequests() {
    goggles::Settings none, some = pilots();
    sim::Request r;
    CHECK(!sim::readRequest("on=1&pilot=ann", some, &r) && r.what == sim::Request::On && !strcmp(r.choice.pilot, "ann"));
    CHECK(r.choice.rate == 29);
    CHECK(!sim::readRequest("on=1&pilot=ann&rate=lora500", some, &r) && r.choice.rate == 29);
    CHECK(has(sim::readRequest("on=1&pilot=ann&rate=k1000", some, &r), "only lora500"));
    CHECK(has(sim::readRequest("on=1&pilot=ann&rate=fast", some, &r), "no such rate"));
    CHECK(has(sim::readRequest("on=1&pilot=ann&rate=much-too-long-a-name", some, &r), "no such rate"));
    CHECK(has(sim::readRequest("rate=k1000&on=1&pilot=ann", some, &r), "only lora500"));
    CHECK(has(sim::readRequest("on=1&pilot=bob", some, &r), "this pilot has no UID"));
    CHECK(has(sim::readRequest("on=1", some, &r), "pilot must say"));
    CHECK(has(sim::readRequest("on=1&pilot=ann", none, &r), "no pilot has a UID"));
    CHECK(!sim::readRequest("on=0", none, &r) && r.what == sim::Request::Off);
    CHECK(!sim::readRequest("reset=1", none, &r) && r.what == sim::Request::Reset);
    CHECK(!sim::readRequest("controller=0", none, &r) && r.what == sim::Request::Controller && !r.keep);
    CHECK(!sim::readRequest("controller=1", none, &r) && r.what == sim::Request::Controller && r.keep);
    CHECK(sim::readRequest("controller=2", none, &r));
    CHECK(sim::readRequest("reset=2", some, &r) && sim::readRequest("on=2", some, &r) && sim::readRequest("", some, &r));
}

static void testBoardAgainst() {
    CHECK(sim::canFollow("c5-gate-modem 7 radio 0, 2440000 kHz") && sim::canFollow("c5-gate-modem 12 radio off"));
    for (const char* old : {"", "c5-gate-modem 6 radio off", "c5-gate-modem", "c5-gate-modem x", "ELRS 9", "c5-gate-modem7"})
        CHECK(!sim::canFollow(old));
    CHECK(!sim::boardAgainst("c5-gate-modem 7 radio off"));
    CHECK(has(sim::boardAgainst(""), "has not said") && has(sim::boardAgainst("c5-gate-modem 6"), "flash it first"));
}

static std::string say(const sim::View& v, const sim::Pad& pad) {
    static char out[4096];
    size_t n = sim::describe(v, v.on ? &pad : nullptr, out, sizeof out);
    CHECK(n == strlen(out) && out[n - 1] == '}');
    int depth = 0, quotes = 0;
    for (size_t i = 0; i < n; ++i) {
        if (out[i] == '"') ++quotes;
        if (quotes % 2) continue;
        if (out[i] == '{' || out[i] == '[') ++depth;
        if (out[i] == '}' || out[i] == ']') --depth;
        CHECK(depth > 0 || i == n - 1);
    }
    CHECK(depth == 0 && quotes % 2 == 0);
    return out;
}
static std::string stateIn(const std::string& json) {
    size_t at = json.find("\"state\":\"");
    return at == std::string::npos ? "" : json.substr(at + 9, json.find('"', at + 9) - at - 9);
}

static void testAnswer(bool print) {
    sim::Pad pad;
    sim::View v;
    v.board = "c5-gate-modem 3";
    CHECK(say(v, pad) == "{\"on\":false,\"controller\":false,\"restarting\":false,\"refused\":null,"
                         "\"receiver\":{\"firmware\":\"c5-gate-modem 3\",\"can_follow\":false}}");
    v.refused = "a race runs";
    CHECK(has(say(v, pad).c_str(), "\"refused\":\"a race runs\""));

    v = sim::View();
    v.on = v.controller = true;
    strcpy(v.choice.pilot, "ann");
    v.choice.rate = 29;
    CHECK(stateIn(say(v, pad)) == "no_receiver");
    CHECK(has(say(v, pad).c_str(), "\"resting\":true,\"channels\":[992,992,172,992,191,"));
    CHECK(has(say(v, pad).c_str(), "\"first_us\":null") && has(say(v, pad).c_str(), "\"came_back\":0,"));
    v.back = 2;
    CHECK(has(say(v, pad).c_str(), "\"came_back\":2,"));
    v.board = "c5-gate-modem 7 radio off";
    CHECK(has(say(v, pad).c_str(), "\"can_follow\":true"));
    v.answers = true;
    CHECK(stateIn(say(v, pad)) == "starting" && has(say(v, pad).c_str(), "\"by_rate\":null"));
    v.taken = v.counted = true;
    v.status.radio = sim::Radio::Dead;
    CHECK(stateIn(say(v, pad)) == "no_radio");
    v.status.radio = sim::Radio::On;
    const char* const names[] = {"nothing", "unmatched", "following", "lost", "other_rate"};
    for (uint8_t i = 0; i < 5; ++i) {
        v.status.state = (elrs::State)i;
        CHECK(stateIn(say(v, pad)) == names[i]);
    }
    v.status.otherRate = 36;
    CHECK(has(say(v, pad).c_str(), "\"other_rate\":36,\"other_rate_name\":\"k1000\""));
    v.status.otherRate = 250;
    CHECK(has(say(v, pad).c_str(), "\"other_rate\":250}"));
    v.status.otherRate = 0;

    // Flying, and then the handset goes silent.
    v.usb = true;
    v.baud = sim::kFastBaud, v.broken = 2, v.firstUs = 412345;
    v.status.state = elrs::State::Following;
    v.status.silentEvery = 128, v.status.ppm = -12;
    v.status.counts.expected = 29761, v.status.counts.received = 29702, v.status.counts.gaps = 3;
    v.status.counts.longestGap = 5, v.status.counts.syncs = 94, v.status.counts.failed = 11;
    for (uint32_t i = 0; i < 100; ++i) {
        sim::Report r;
        pad.packet(sticks(1, 240 + i % 40), 4000000 + i * 2000, 60);
        pad.take(&r, 4000000 + i * 2000 + 30);
        pad.fetched(4000000 + i * 2000 + 30 + i * 10);
    }
    const uint32_t last = 4000000 + 99 * 2000;
    std::string on = say(v, pad);
    if (print) printf("%s\n", on.c_str());
    CHECK(has(on.c_str(), "\"resting\":false,\"channels\":[172,172,172,172,1792,191,"));
    CHECK(has(on.c_str(), "\"by_rate\":{\"slot_us\":2000,\"air_us\":1507,\"expected\":29761,\"received\":29702,\"lost\":59,"
                          "\"gaps\":3,\"longest_gap\":5,\"longest_gap_us\":10000,"));
    CHECK(has(on.c_str(), "\"to_computer\":{\"mean\":495,"));
    CHECK(has(on.c_str(), "\"first_us\":412345,\"uart\":{\"baud\":2000000,\"broken\":2}"));
    pad.tick(last + 200000);
    v.status.state = elrs::State::Lost;
    CHECK(stateIn(say(v, pad)) == "lost" && has(say(v, pad).c_str(), "\"resting\":true,\"channels\":[992,992,172,"));

    // The longest text there can be is short of the API's 16 KB, and one
    // that does not fit is cut, never written past its end.
    v.status.counts.expected = v.status.counts.gaps = v.status.counts.longestGap = 0xFFFFFFFF;
    CHECK(say(v, pad).size() < 2000);
    char small[50];
    CHECK(sim::describe(v, &pad, small, sizeof small) == sizeof small - 1 && !small[49]);
}

int main(int argc, char**) {
    testFrames();
    testTalk();
    testReport();
    testPad();
    testDelays();
    testKept();
    testRequests();
    testBoardAgainst();
    testAnswer(argc > 1);
    printf("test_sim: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
