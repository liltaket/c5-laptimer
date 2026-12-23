// The base station as a simulator's game controller, without its radio and
// USB: the frames between the boards, the controller's reports and times,
// the mode's way over a restart, what a request may do, and the answer.
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <type_traits>

#include "sim_mode.h"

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
    CHECK(sim::wireUs(sim::kSticksFrame) == 285);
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

static void testPad() {
    sim::Pad pad;
    sim::Report r;
    CHECK(!pad.any() && !pad.take(&r, 0));
    // Before the first packet: sticks in the middle, all switches off.
    CHECK(pad.report().axis[0] == pad.report().axis[3] && pad.report().axis[0] > 32700 && pad.report().buttons == 0);

    const uint32_t t = 0xFFFFFFFFu - 1000;   // the clock wraps
    pad.packet(sticks(1), t);
    CHECK(pad.any() && pad.lastAtUs() == t);
    CHECK(pad.take(&r, t + 50) && r.axis[0] == 0 && r.buttons == 1);
    CHECK(!pad.take(&r, t + 60));   // once
    // Two more before the computer fetched it: only the newest goes out.
    pad.packet(sticks(1), t + 2000);
    pad.packet(sticks(0), t + 4000);
    pad.fetched(t + 4100);
    CHECK(pad.replaced() == 1 && pad.take(&r, t + 4110) && r.buttons == 0);
    pad.fetched(t + 4400);
    pad.fetched(t + 9000);   // of nothing
    CHECK(pad.packets() == 3 && pad.times().held.count() == 3 && pad.times().total.count() == 2);
    CHECK(pad.times().toUsb.largest() == 110 && pad.times().toUsb.mean() == 80);
    CHECK(pad.times().toComputer.largest() == 4050 && pad.times().total.largest() == 100 + 285 + 4100);
    // USB did not take it: it waits on, and a newer one still replaces it.
    pad.packet(sticks(1), t + 10000);
    CHECK(pad.take(&r, t + 10010));
    pad.refused();
    pad.fetched(t + 10020);
    CHECK(pad.times().total.count() == 2);
    CHECK(pad.take(&r, t + 10030) && r.buttons == 1);
    // New numbers: the report on its way is not in them, the sticks stay.
    pad.resetTimes();
    pad.fetched(t + 10040);
    CHECK(pad.times().total.count() == 0 && pad.packets() == 0 && pad.replaced() == 0 && pad.any() && pad.report().buttons == 1);
    const sim::Pad fresh;
    CHECK(sameTimes(pad, fresh));

    // Another pilot, with one report on its way and one waiting: all as new.
    pad.packet(sticks(1), t + 12000);
    CHECK(pad.take(&r, t + 12010));
    pad.fetched(t + 12300);
    pad.packet(sticks(1), t + 14000);
    CHECK(pad.take(&r, t + 14010));
    pad.packet(sticks(1), t + 16000);
    pad.packet(sticks(1), t + 18000);
    CHECK(pad.replaced() == 1 && !sameTimes(pad, fresh));
    pad.restart();
    CHECK(!pad.any() && pad.lastAtUs() == 0 && pad.packets() == 0 && pad.replaced() == 0);
    CHECK(!memcmp(pad.channels(), fresh.channels(), elrs::kControls * sizeof *fresh.channels()));
    pad.fetched(t + 18100);
    CHECK(!pad.take(&r, t + 18110) && sameTimes(pad, fresh));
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

static void testHandover() {
    sim::Choice c, got;
    strcpy(c.pilot, "p7");
    c.rate = 29;
    sim::Handover ram, good;
    sim::leave(&good, c);
    ram = good;
    CHECK(sim::collect(&ram, &got) && !strcmp(got.pilot, "p7") && got.rate == 29);
    CHECK(!sim::collect(&ram, &got));   // for one start only
    // Any wrong bit gives the normal mode, and is wiped as well.
    for (size_t bit = 0; bit < 8 * sizeof ram; ++bit) {
        if (bit / 8 >= offsetof(sim::Handover, choice) + sizeof ram.choice && bit / 8 < offsetof(sim::Handover, check))
            continue;   // of no field
        sim::leave(&ram, c);
        unsigned char* p = reinterpret_cast<unsigned char*>(&ram);
        p[bit / 8] ^= (unsigned char)(1 << bit % 8);
        CHECK(!sim::collect(&ram, &got) && !sim::collect(&ram, &got));
    }
    // What RAM holds after power-on.
    for (int fill : {0x00, 0xFF, 0xA5}) {
        memset(static_cast<void*>(&ram), fill, sizeof ram);
        CHECK(!sim::collect(&ram, &got));
    }
    for (int i = 0; i < 100000; ++i) {
        for (size_t b = 0; b < sizeof ram; ++b) reinterpret_cast<unsigned char*>(&ram)[b] = (unsigned char)rnd();
        if (i & 1) ram.magic = good.magic;   // even with the right magic
        if (sim::collect(&ram, &got)) CHECK(false);
    }
    // A name without an end is refused even with its check right.
    memset(c.pilot, 'x', sizeof c.pilot);
    sim::leave(&ram, c);
    CHECK(!sim::collect(&ram, &got));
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
    CHECK(sim::readRequest("reset=2", some, &r) && sim::readRequest("on=2", some, &r) && sim::readRequest("", some, &r));
}

static void testAgainst() {
    CHECK(sim::boardOf("c5-sim-receiver 1") == sim::Board::Sim && sim::boardOf("") == sim::Board::Unknown);
    CHECK(sim::boardOf("c5-gate-modem 3") == sim::Board::Modem && sim::boardOf("something") == sim::Board::Other);
    sim::Normal n;
    CHECK(has(sim::against(n), "has not said"));
    n.board = sim::Board::Modem;
    CHECK(has(sim::against(n), "flash it first"));
    n.board = sim::Board::Other;
    CHECK(has(sim::against(n), "flash it first"));
    n.board = sim::Board::Sim;
    CHECK(!sim::against(n));
    sim::Normal x = n;
    x.race = "a race runs";
    CHECK(has(sim::against(x), "a race runs"));
    x = n, x.roundOn = true;
    CHECK(has(sim::against(x), "round"));
    x = n, x.timerUpdate = true;
    CHECK(has(sim::against(x), "timer's update"));
    x = n, x.ownUpdate = true;
    CHECK(has(sim::against(x), "own firmware"));
}

static std::string say(const sim::View& v, const sim::Pad& pad) {
    static char out[4096];
    size_t n = sim::describe(v, pad, out, sizeof out);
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
    CHECK(say(v, pad) == "{\"on\":false,\"restarting\":false,\"refused\":null,"
                         "\"receiver\":{\"firmware\":\"c5-gate-modem 3\",\"runs\":\"modem\"}}");
    v.refused = "a race runs";
    CHECK(has(say(v, pad).c_str(), "\"refused\":\"a race runs\""));

    v = sim::View();
    v.on = true;
    strcpy(v.choice.pilot, "ann");
    v.choice.rate = 29;
    v.nowUs = 5000000;
    CHECK(stateIn(say(v, pad)) == "no_receiver" && has(say(v, pad).c_str(), "\"channels\":null"));
    v.board = "c5-gate-modem 3";
    CHECK(stateIn(say(v, pad)) == "wrong_firmware");
    v.board = "c5-sim-receiver 1";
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

    // Flying, and then the handset goes silent: the last sticks stay.
    v.usb = true;
    v.status.state = elrs::State::Following;
    v.status.silentEvery = 128, v.status.ppm = -12;
    v.status.counts.expected = 29761, v.status.counts.received = 29702, v.status.counts.gaps = 3;
    v.status.counts.longestGap = 5, v.status.counts.syncs = 94, v.status.counts.failed = 11;
    for (uint32_t i = 0; i < 100; ++i) {
        sim::Report r;
        pad.packet(sticks(1, 240 + i % 40), 4000000 + i * 2000);
        pad.take(&r, 4000000 + i * 2000 + 30);
        pad.fetched(4000000 + i * 2000 + 30 + i * 10);
    }
    v.nowUs = pad.lastAtUs() + 2000;
    std::string on = say(v, pad);
    if (print) printf("%s\n", on.c_str());
    CHECK(has(on.c_str(), "\"holding\":false,\"channels\":[172,172,172,172,1792,191,"));
    CHECK(has(on.c_str(), "\"by_rate\":{\"slot_us\":2000,\"air_us\":1507,\"expected\":29761,\"received\":29702,\"lost\":59,"
                          "\"gaps\":3,\"longest_gap\":5,\"longest_gap_us\":10000,"));
    CHECK(has(on.c_str(), "\"to_computer\":{\"mean\":495,"));
    v.nowUs = pad.lastAtUs() + 200000;
    CHECK(has(say(v, pad).c_str(), "\"holding\":true"));
    v.nowUs = pad.lastAtUs() + 2000;
    v.status.state = elrs::State::Lost;
    CHECK(has(say(v, pad).c_str(), "\"holding\":true,\"channels\":[172,"));

    // The longest text there can be is short of the API's 16 KB, and one
    // that does not fit is cut, never written past its end.
    v.status.counts.expected = v.status.counts.gaps = v.status.counts.longestGap = 0xFFFFFFFF;
    CHECK(say(v, pad).size() < 2000);
    char small[50];
    CHECK(sim::describe(v, pad, small, sizeof small) == sizeof small - 1 && !small[49]);
}

int main(int argc, char**) {
    testFrames();
    testReport();
    testPad();
    testDelays();
    testHandover();
    testRequests();
    testAgainst();
    testAnswer(argc > 1);
    printf("test_sim: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
