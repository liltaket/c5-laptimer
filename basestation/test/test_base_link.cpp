// The base station's link logic (common/base_link.cpp) against the timer's
// real end of the link (firmware/src/gate_link.cpp), over a simulated air:
// packets take their time on it, a radio that sends hears nothing, and
// packets can be lost.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "bridge_end.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static bool has(const std::string& s, const char* part) {
    bool ok = s.find(part) != std::string::npos;
    if (!ok) printf("  missing %s in %s\n", part, s.c_str());
    return ok;
}

static void testConnectAndSlots() {
    Timer t(4321);
    t.state.levels[0] = 3000;
    t.state.levels[2] = 520;
    Air a(&t);
    std::string s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"up\":false") && has(s, "\"timer\":null") && has(s, "\"slots\":null"));
    a.run(1000);
    CHECK(a.link.linkUp(a.now) && a.link.boot() == 4321);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"up\":true") && has(s, "\"boot\":4321") && has(s, "\"rssi\":-70") && has(s, "\"to_timer\":{\"loss\":0,\"rssi\":-80,\"snr\":1.5}"));
    CHECK(has(s, "\"slots\":[{\"on\":true,\"mhz\":5658,\"t\":1000},{\"on\":false,\"mhz\":5695"));
    CHECK(has(s, "\"seats\":1") && has(s, "\"loss\":0"));
    CHECK(has(s, "\"levels\":[2992,0,512,0,0,0,0,0]"));   // to 16 units
}

// A timer that has just started answers a seat read only once its scan
// runs, which may be after the base has given the read up: it asks again.
static void testSlotsReadAgain() {
    Timer t(4321);
    t.state.slotsCurrent = false;
    t.lastSlot = {0, true, 5658, 1000, -1};
    t.applyAtMs = 1000 + 50000 + base::kCmdExpireMs + 3000;
    Air a(&t);
    a.run(base::kCmdExpireMs + 1000);
    std::string s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"slots\":null") && a.link.failedCommands() == 0);   // the link's own read, not the page's
    a.run(5000);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"slots\":[{\"on\":true,\"mhz\":5658,\"t\":1000}") && has(s, "\"error\":null"));
}

// A poll that waits for its turn stays due when another set comes meanwhile, or
// that one would put it off each time.
static void testStaysDue() {
    Timer t(4321);
    Air a(&t);
    a.run(base::kBusyAfterCmdMs + 10000);
    base::Turns& ring = a.link.ring();
    const auto others = [&] {
        for (uint16_t net : {40, 50, 60, 40, 50, 60}) ring.heard(net, true, a.now);
    };
    for (int i = 0; i < 1000 && !a.link.awaiting(); ++i) a.run(1);
    for (int i = 0; i < 1000 && a.link.awaiting(); ++i) a.run(1);
    others();
    CHECK(!a.link.due(a.now + base::kIdleGapMs));   // not due yet: it waits longer
    a.run(30000 + 2000);
    CHECK(!ring.others(a.now));
    for (int i = 0; i < 1000 && !a.link.awaiting(); ++i) a.run(1);
    for (int i = 0; i < 1000 && a.link.awaiting(); ++i) a.run(1);
    CHECK(a.link.due(a.now + base::kIdleGapMs));
    others();
    CHECK(a.link.due(a.now + base::kIdleGapMs));
}

static void testPassesArriveOnceInOrder() {
    Timer t(7);
    Air a(&t);
    a.run(500);
    for (int i = 0; i < 5; ++i) t.station.addPass((uint8_t)i, 60000 + 1000 * i, 900);
    a.run(400);
    CHECK(a.link.passCount() == 5);
    CHECK(a.link.pass(1)->seat == 0 && a.link.pass(5)->ms == 64000 && a.link.pass(5)->boot == 7);
    // Replies lost: the passes come when the link is back, once each.
    a.loseDown = true;
    t.station.addPass(2, 70000, 800);
    t.station.addPass(3, 71000, 800 | laprf::kDoubt);
    a.run(1000);
    CHECK(a.link.passCount() == 5 && !a.link.linkUp(a.now + 2000));
    a.loseDown = false;
    a.run(1000);   // after a lost poll there is a turn for a guest once
    CHECK(a.link.passCount() == 7 && a.link.pass(7)->id == 7 && t.station.waiting() == 0);
    std::string s = a.api("GET", "/api/state", "since=5");
    CHECK(has(s, "\"passes\":[{\"n\":6,\"boot\":7,\"id\":6,\"seat\":2,\"ms\":70000,\"peak\":800},{\"n\":7,"));
    CHECK(has(s, "\"seat\":3,\"ms\":71000,\"peak\":800,\"doubt\":1}],\"next\":7}"));
    s = a.api("GET", "/api/state", "since=7");
    CHECK(has(s, "\"passes\":[],\"next\":7}"));
}

static void testCommandsOnceWithLoss() {
    Timer t(9);
    Air a(&t);
    a.run(500);
    int status;
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=3000", &status), "\"ok\":true") && status == 200);
    // Every reply lost for a while: the start is sent again and again but
    // carried out once.
    a.loseDown = true;
    a.run(600);
    a.loseDown = false;
    a.run(1000);   // after a lost poll there is a turn for a guest once
    CHECK(t.starts == 1 && t.lastDelay == 3000 && a.link.pendingCommands() == 0);
    std::string s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"race\":2") && has(s, "\"pending\":0"));
    a.api("POST", "/api/cmd", "cmd=stop");
    a.run(300);
    CHECK(t.stops == 1 && a.link.race() == gate::kRaceStopped);

    CHECK(has(a.api("POST", "/api/cmd", "cmd=slot&seat=5&on=1&mhz=5880&t=1200&g=40"), "\"ok\":true"));
    a.run(500);
    CHECK(t.slotSets == 1 && t.lastSlot.seat == 5 && t.lastSlot.mhz == 5880 && t.lastSlot.gain == 40);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "{\"on\":true,\"mhz\":5880,\"t\":1200}"));   // read back once the timer applied it
}

static void testCommandExpires() {
    Timer t(11);
    Air a(&t);
    a.run(500);
    a.loseUp = true;   // the timer hears nothing
    a.api("POST", "/api/cmd", "cmd=start");
    a.run(base::kCmdExpireMs + 500);
    // Sent, but perhaps only the answers were lost: the next one tells.
    CHECK(a.link.failedCommands() == 0 && has(a.api("GET", "/api/state", ""), "\"what\":\"the race start\",\"ms\":5500,\"sending\":false}"));
    a.loseUp = false;
    a.run(2000);
    CHECK(t.starts == 0 && a.link.failedCommands() == 1 && a.link.pendingCommands() == 0);
    CHECK(has(a.api("GET", "/api/state", ""), "\"error\":\"the timer did not confirm the race start\""));
    // So with a stop, which is still good when it comes late: the round goes on, and that is what is told.
    a.api("POST", "/api/cmd", "cmd=start&delay=0");
    a.run(3000);
    CHECK(t.starts == 1 && t.session.state() == racelogic::State::Running);
    a.loseUp = true;
    a.api("POST", "/api/cmd", "cmd=stop");
    a.run(base::kCmdPatienceMs + 500);
    a.loseUp = false;
    a.run(3000);
    CHECK(t.stops == 0 && t.session.state() == racelogic::State::Running && a.link.failedCommands() == 2 && a.link.pendingCommands() == 0);
    CHECK(has(a.api("GET", "/api/state", ""), "\"state\":\"running\"") && has(a.api("GET", "/api/state", ""), "\"error\":\"the timer did not confirm the race stop\""));
}

// Carried out, but every answer lost for longer than a command may take: it
// is told as failed, and taken back when the timer answers again.
static void testDoneAfterAll() {
    Timer t(12);
    Air a(&t);
    a.run(1500);
    CHECK(has(a.api("GET", "/api/state", ""), "\"failed\":0,\"late\":0,\"waiting\":null,\"error\":null"));
    a.loseDown = true;
    a.api("POST", "/api/cmd", "cmd=start");
    a.run(1000);
    CHECK(t.starts == 1 && has(a.api("GET", "/api/state", ""), "\"what\":\"the race start\",\"ms\":1000,\"sending\":true}"));
    a.run(base::kCmdExpireMs + base::kDoubtMs);
    CHECK(a.link.failedCommands() == 1 && !a.link.waits(gate::kCmdRaceStart));
    CHECK(has(a.api("GET", "/api/state", ""), "\"waiting\":null,\"error\":\"the timer did not confirm the race start\""));
    a.loseDown = false;
    a.run(3000);
    CHECK(t.starts == 1 && a.link.failedCommands() == 1 && a.link.lateCommands() == 1);
    CHECK(has(a.api("GET", "/api/state", ""), "\"failed\":1,\"late\":1,\"waiting\":null,\"error\":null"));
}

// A start with a last moment (by): none after it, wherever it was held up.
static void testStartBy() {
    int status;
    char form[64];
    auto by = [&](Air& a, int ms) {   // ms from now, on the clock the page is told
        std::string s = a.api("GET", "/api/state", "");
        size_t at = s.find("\"now\":");
        unsigned long now = at == std::string::npos ? 0 : strtoul(s.c_str() + at + 6, nullptr, 10);
        snprintf(form, sizeof form, "cmd=start&delay=2000&by=%lu", now + ms);
        return form;
    };
    {
        Timer t(61);
        Air a(&t);
        CHECK(has(a.api("POST", "/api/cmd", by(a, 8000), &status), "does not fit") && status == 400);   // no timer heard
        a.run(1500);
        // Held up between the page and the base station.
        CHECK(has(a.api("POST", "/api/cmd", by(a, -500), &status), "too late") && status == 400);
        CHECK(has(a.api("POST", "/api/cmd", by(a, 60000)), "press Start again\"}"));   // the clock of an earlier start
        a.run(1000);
        CHECK(t.starts == 0 && a.link.pendingCommands() == 0);
        CHECK(has(a.api("POST", "/api/cmd", by(a, 8000)), "\"ok\":true"));
        a.run(500);
        CHECK(t.starts == 1 && t.lastDelay == 2000);
    }
    // Held up in the queue: none is carried out after its last moment, and
    // it is told as not confirmed, whenever the link comes back.
    for (air::Modulation m : {kFast, air::kModulation}) {
        unsigned early = 0, late = 0;
        for (unsigned k = 0; k < 130; ++k) {
            // The link comes back at any time up to past the last moment,
            // which falls anywhere in a cycle of polls.
            const uint32_t limit = 1500 + 37 * k % 500, gone = 20 * k * limit / 2000;
            Timer t(62);
            Air a(&t, m);
            a.run(4000);
            a.loseUp = true;
            CHECK(has(a.api("POST", "/api/cmd", by(a, (int)limit)), "\"ok\":true"));
            const uint32_t last = a.now + limit;
            uint32_t at = 0;
            for (uint32_t i = 0; i < 4000; ++i) {
                if (i == gone) a.loseUp = false;
                a.run(1);
                if (t.starts && !at) at = a.now;
            }
            CHECK(!at || at <= last);
            ++(at ? early : late);
            if (!at) CHECK(has(a.api("GET", "/api/state", ""), "\"error\":\"the timer did not confirm the race start\""));
            CHECK(t.starts <= 1);
            a.run(1500);
            CHECK(t.starts == (at ? 1 : 0) && a.link.pendingCommands() == 0);
        }
        CHECK(early > 60 && late > 25);
    }
    // The timer restarts while one waits: it was not for the new start. One
    // without a last moment is carried out as before.
    for (bool limit : {true, false}) {
        Timer t1(63), t2(64);
        Air a(&t1);
        a.run(1500);
        a.loseUp = true;
        CHECK(has(a.api("POST", "/api/cmd", limit ? by(a, 8000) : "cmd=start&delay=2000"), "\"ok\":true"));
        a.run(300);
        a.timer = &t2;
        a.loseUp = false;
        a.run(3000);
        CHECK(a.link.boot() == 64 && t1.starts == 0 && t2.starts == (limit ? 0 : 1));
        CHECK(a.link.failedCommands() == (limit ? 1u : 0u) && a.link.pendingCommands() == 0);
    }
}

// A stop that names its round (start) and comes late spares the next one.
static void testStopOfRound() {
    char form[48];
    auto stop = [&](unsigned long start) {
        snprintf(form, sizeof form, "cmd=stop&start=%lu", start);
        return form;
    };
    auto start = [](Air& a) {   // of the last round, as the page reads it
        std::string s = a.api("GET", "/api/state", "");
        size_t at = s.rfind("\"start\":");
        return at == std::string::npos ? 0 : strtoul(s.c_str() + at + 8, nullptr, 10);
    };
    Timer t(65);
    Air a(&t);
    a.run(1500);
    unsigned long first = 0;
    for (int round = 0; round < 2; ++round) {
        CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=2000"), "\"ok\":true"));
        a.run(round ? 1000 : 4000);   // the second is still staged
        unsigned long now = start(a);
        CHECK(now == t.session.current()->startMs && now != first);
        if (round) {
            CHECK(has(a.api("POST", "/api/cmd", stop(first)), "\"ok\":true"));
            a.run(500);
            CHECK(t.session.state() == racelogic::State::Staging && t.stops == 1);
            CHECK(has(a.api("GET", "/api/state", ""), "\"error\":\"the timer refused the race stop: another round has started since\""));
            a.run(2000);
            a.api("POST", "/api/cmd", stop(first));
            a.run(500);
            CHECK(t.session.state() == racelogic::State::Running && t.stops == 1);
        }
        a.loseDownEvery = 2;   // its own round, however often it is sent
        a.api("POST", "/api/cmd", stop(now));
        a.run(1500);
        a.loseDownEvery = 0;
        a.run(500);
        CHECK(t.session.state() == racelogic::State::Idle && t.stops == round + 1);
        CHECK(has(a.api("GET", "/api/state", ""), "\"error\":null"));
        first = now;
    }
    // Without a round, or one that cannot be read, any is stopped.
    for (const char* any : {"cmd=stop", "cmd=stop&start=null"}) {
        a.api("POST", "/api/cmd", "cmd=start&delay=0");
        a.run(1000);
        int before = t.stops;
        a.api("POST", "/api/cmd", any);
        a.run(500);
        CHECK(t.stops == before + 1 && t.session.state() == racelogic::State::Idle);
    }
}

static void testTimerRestart() {
    Timer t1(100);
    Air a(&t1);
    a.run(300);
    a.api("POST", "/api/cmd", "cmd=stop");
    a.run(300);
    t1.station.addPass(0, 1, 1);
    a.run(300);
    CHECK(a.link.passCount() == 1);
    // A new boot: its pass 1 is a new pass, and its command numbers start
    // again, so ours follow the timer's.
    Timer t2(200);
    a.timer = &t2;
    t2.station.addPass(4, 2, 2);
    a.run(500);
    CHECK(a.link.boot() == 200 && a.link.passCount() == 2 && a.link.pass(2)->boot == 200);
    a.api("POST", "/api/cmd", "cmd=stop");
    a.run(300);
    CHECK(t2.stops == 1);
}

static void testApiRefusals() {
    Timer t(1);
    Air a(&t);
    int status;
    CHECK(has(a.api("POST", "/api/cmd", "cmd=slot&seat=8&on=1&mhz=5800&t=1", &status), "value out of range") &&
          status == 400);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=slot&seat=0&on=1&mhz=2400&t=1"), "5180-5917"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=slot&seat=0&on=1&mhz=5800"), "need seat"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=70000"), "delay"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=fly"), "unknown cmd"));
    CHECK(has(a.api("GET", "/api/cmd", ""), "no such API"));
    for (unsigned i = 0; i < base::kCmds; ++i) a.api("POST", "/api/cmd", "cmd=stop");
    CHECK(has(a.api("POST", "/api/cmd", "cmd=stop"), "too many"));
    long v;
    CHECK(base::formInt("a=1&since=42", "since", &v) && v == 42);
    CHECK(!base::formInt("xsince=4", "since", &v));
    CHECK(!base::formInt("since=4x", "since", &v));
}

static void testManyPasses() {
    Timer t(3);
    Air a(&t);
    a.run(300);
    // 20 a second: more than any race, within what the polls may carry.
    for (unsigned i = 0; i < 300; ++i) {
        t.station.addPass((uint8_t)(i % 8), i * 50, 0);
        a.run(50);
    }
    a.run(500);
    CHECK(a.link.passCount() == 300 && !a.link.pass(1) && a.link.pass(300));
    int status;
    std::string s = a.api("GET", "/api/state", "since=0", &status);
    CHECK(status == 200 && has(s, "{\"n\":45,") && has(s, "\"next\":108}"));   // the oldest kept, kPassesPerAnswer of them
}

// What the base station's LapRF (station/src/laprf_gate.cpp) reads: the
// seats once all are in, and pass times on its own clock.
static void testSeatsAndClock() {
    Timer t(4321);
    Air a(&t);
    uint32_t local = 0;
    CHECK(!a.link.slots() && !a.link.toLocalMs(51000, &local));
    a.run(1000);
    const gate::Slot* s = a.link.slots();
    CHECK(s && s[0].on && s[0].mhz == 5658 && s[0].threshold == 1000 && !s[1].on);
    // The timer runs 50 s ahead here. A status is on its way for a turn and
    // its time on the air, whatever the speed, and only the turn is not known.
    const uint32_t flight = Air::kTurnMs + 2;
    CHECK(a.link.toLocalMs(51000, &local) && local >= 1000 && local <= 1000 + flight);
    Air slow(&t, air::kModulation);
    slow.run(3000);
    uint32_t to;
    CHECK(slow.link.toLocalMs(51000, &local) && local >= 1000 && local <= 1000 + flight);
    CHECK(slow.link.sentUpTo(&to) && to + base::kTellMs < 54000 && to + base::kTellMs > 53000);
    a.link.toLocalMs(51000, &local);
    uint32_t first = local;
    a.run(25000);   // replies as quick as ever: the offset stays within its creep
    CHECK(a.link.toLocalMs(51000, &local) && (local == first || local == first + 1));
    Timer later(4322);   // a new timer boot: no offset until its status
    a.timer = &later;
    a.run(1);
    a.run(1000);
    CHECK(a.link.boot() == 4322 && a.link.toLocalMs(51000, &local) && local >= 1000 && local <= 1000 + flight);
}

// A seat changed at the timer itself (its page, LapRF) reaches the base.
static void testSeatChangedAtTimer() {
    Timer t(4321);
    Air a(&t);
    a.run(1000);
    CHECK(a.link.slots() && a.link.slots()[6].threshold == 1000);
    t.state.slots[6] = {true, 5880, 2400};
    a.run(2000);
    const gate::Slot* s = a.link.slots();
    CHECK(s && s[6].on && s[6].mhz == 5880 && s[6].threshold == 2400);
    CHECK(a.link.pendingCommands() == 0);   // read once, not again and again
}

static long number(const std::string& s, const char* key) {
    size_t at = s.find(key);
    return at == std::string::npos ? -999 : strtol(s.c_str() + at + strlen(key), nullptr, 10);
}

// Each way counted apart: polls the timer did not hear, replies that did
// not come back.
static void testLossEachWay() {
    Timer t(9);
    Air a(&t);
    a.loseUpEvery = 4;     // a quarter of the polls
    a.loseDownEvery = 5;   // a fifth of the replies
    a.run(20000);
    std::string s = a.api("GET", "/api/state", "");
    long to = number(s, "\"to_timer\":{\"loss\":"), from = number(s, "\"from_timer\":{\"loss\":");
    CHECK(to >= 20 && to <= 30);
    CHECK(from >= 15 && from <= 25);
    CHECK(has(s, "\"snr\":1.5}") && has(s, "\"sf\":7,\"bw_khz\":812,\"snr_floor\":-7.5,\"poll_ms\":"));
}

// What the timer's radio could not read, counted from the first status after
// the timer's start: the timer says the low byte.
static void testTimerBad() {
    Timer t(9);
    Air a(&t);
    a.run(1000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"timer_bad\":null"));   // an older timer
    t.state.countsBad = true, t.state.badCrc = 250, t.state.badHeader = 3;
    a.run(3000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"timer_bad\":{\"crc\":0,\"header\":0}"));
    t.state.badCrc = 4, t.state.badHeader = 5;   // 260 and 5
    a.run(3000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"timer_bad\":{\"crc\":10,\"header\":2}"));
    a.run(3000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"timer_bad\":{\"crc\":10,\"header\":2}"));
}

// The modem's noise readings show with the replies, until they go stale.
static void testNoise() {
    Timer t(9);
    Air a(&t);
    a.run(1000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"snr\":9.5,\"noise\":null,\"noise_peak\":null}"));
    a.link.noise(-104, -96, a.now);
    a.run(1000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"snr\":9.5,\"noise\":-104,\"noise_peak\":-96}"));
    a.run(base::kNoiseStaleMs);
    CHECK(has(a.api("GET", "/api/state", ""), "\"noise\":null,\"noise_peak\":null}"));
}

// The station reads its clock before it hands over what the modem said: a
// command queued by an answer must not look 4 s too old to the next poll.
static void testClockReadBefore() {
    Timer t(16);
    base::Link link;
    link.setModulation(air::kModulation);
    uint8_t out[sx::kMaxPayload], answer[sx::kMaxPayload];
    uint32_t now = 5000;
    size_t n = link.poll(now, out, sizeof out);
    CHECK(n > 0);
    link.sendDone(true, now + 100);
    size_t m = t.answer(out, n, answer);   // the timer's first answer: the base asks for the seats, session and detection
    link.received(answer, m, -60, 8, now + 250);
    CHECK(link.pendingCommands() == 4);
    CHECK(link.poll(now + 249, out, sizeof out) == 0 && link.pendingCommands() == 4 && link.failedCommands() == 0);
    n = link.poll(now + 250 + base::kPollGapMs, out, sizeof out);
    lorapkt::Packet pkt;
    gate::Poll q;
    CHECK(n && lorapkt::decode(out, n, pkt) && gate::decodePoll(pkt, q) && q.cmd == gate::kCmdGetSlots);
}

// The timer's battery shows on the page, and its charging is set from it.
static void testPower() {
    Timer t(15);
    Air a(&t, air::kModulation);
    hw::Power& p = t.state.power;
    p.poeMv.set(46000);   // not carried over the link
    p.batMv.set(3850);
    p.battery.set(true);
    p.tempC.set(21.4f);
    p.tsPct.set(48.9f);   // not carried over the link
    p.source = hw::Source::Poe;
    p.charge = hw::Charge::Fast;
    p.chargeMa.set(1000);
    p.faults.set(0);
    t.state.gps.receiver = hw::GpsReceiver::Ok;
    t.state.gps.sats.set(9);
    t.state.gps.inView.set(12);
    t.state.gps.fix = true;
    CHECK(has(a.api("GET", "/api/state", ""), "\"timer\":null"));
    // Turning off is refused before the timer's power is known.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=poweroff"), "\"ok\":false"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=power&charge=0"), "need charge, max_ma and full_mv"));
    a.run(3000);
    std::string s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"power\":{\"poe_mv\":null,\"vbus_mv\":null,\"sys_mv\":null,\"battery\":true,\"bat_mv\":3860,\"bat_pct\":"));
    CHECK(has(s, "\"charge\":\"fast\",\"charge_ma\":1000,\"source\":\"poe\",\"faults\":0,\"low\":false,"
                 "\"turning_off\":false,\"temp_c\":21.0,\"cold\":false,\"hot\":false,\"throttled\":false,\"ts_pct\":null,"
                 "\"settings\":{\"charge\":true,\"max_ma\":1024,\"full_mv\":4208}},"
                 "\"gps\":{\"fix\":true,\"sats\":9,\"in_view\":12,\"receiver\":\"ok\"},"));

    // Charging settings: what is left out stays, steps round down, too much is refused.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=power&max_ma=2048"), "max_ma must be 256-1024, full_mv 4000-4208"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=power&full_mv=4300"), "\"ok\":false"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=power&max_ma=500&full_mv=4100"), "\"ok\":true"));
    a.run(2000);
    CHECK(t.powerSets == 1 && p.settings.charge && p.settings.maxMa == 448 && p.settings.fullMv == 4096);
    CHECK(has(a.api("GET", "/api/state", ""), "\"settings\":{\"charge\":true,\"max_ma\":448,\"full_mv\":4096}"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=power&charge=0"), "\"ok\":true"));
    a.run(2000);
    CHECK(t.powerSets == 2 && !p.settings.charge && p.settings.maxMa == 448);

    // Power saving settings: all five, checked by the timer's rule, carried over.
    CHECK(has(a.api("GET", "/api/state", ""),
              "\"saving\":{\"rest\":true,\"rest_min\":15,\"looks_per_s\":4,\"eth_off\":true,\"gps_sleep\":true},"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=saving&rest=1&rest_min=0&looks_per_s=4&eth_off=1&gps_sleep=1"),
              "rest_min must be 1-240, looks_per_s 1-8"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=saving&rest=1&rest_min=30&looks_per_s=9&eth_off=1&gps_sleep=1"),
              "\"ok\":false"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=saving&rest=0&rest_min=240&looks_per_s=2&eth_off=1&gps_sleep=0"),
              "\"ok\":true"));
    a.run(2000);
    CHECK(t.savingSets == 1 && !t.saving.rest && t.saving.restMin == 240 && t.saving.looksPerS == 2 &&
          t.saving.ethOff && !t.saving.gpsSleep);
    // The status carries them back, and what is left out stays.
    a.run(3000);
    CHECK(has(a.api("GET", "/api/state", ""),
              "\"saving\":{\"rest\":false,\"rest_min\":240,\"looks_per_s\":2,\"eth_off\":true,\"gps_sleep\":false}"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=saving&rest=1"), "\"ok\":true"));
    a.run(2000);
    CHECK(t.savingSets == 2 && t.saving.rest && t.saving.restMin == 240 && t.saving.looksPerS == 2 && !t.saving.gpsSleep);

    // Turning off: refused on outside power, carried out on battery.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=poweroff"), "not on battery"));
    p.source = hw::Source::Battery;
    p.charge = hw::Charge::None;
    a.run(2000);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=poweroff"), "\"ok\":true"));
    a.run(2000);
    CHECK(t.turnOffs == 1 && has(a.api("GET", "/api/state", ""), "\"source\":\"battery\",\"faults\":0,\"low\":false,\"turning_off\":true"));
    // The last word stays on the page once the timer is gone.
    a.loseDown = true;
    a.run(20000);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"up\":false") && has(s, "\"turning_off\":true"));
}

// The link at the modulation it uses, with packets that take their time.
// The longest a pass or a command waits: the poll on the air and its reply,
// the longest, then the next poll and the reply that carries the pass.
static uint32_t cycleMs(const Air& a) {
    return a.airMs(gate::kLongestReply) + Air::kTurnMs + a.airMs(gate::kLongestReply) + base::kPollGapMs;
}

static void testDefaultModulation() {
    Timer t(10);
    Air a(&t, air::kModulation);
    a.run(3000);
    CHECK(a.link.linkUp(a.now) && a.collisions == 0);
    // Idle, a poll and a short reply a cycle.
    uint32_t idle = a.airMs(gate::kPollBytes) + Air::kTurnMs + a.airMs(lorapkt::kHeader + 6) + base::kPollGapMs;
    CHECK(a.link.pollCycleMs() >= idle - 2 && a.link.pollCycleMs() <= idle + 60);
    // A pass arrives within two cycles, whenever it is made.
    uint32_t worst = 0;
    for (int i = 0; i < 20; ++i) {
        uint32_t before = a.link.passCount();
        t.station.addPass((uint8_t)(i % 8), 100 + i, 0);
        uint32_t start = a.now;
        while (a.link.passCount() == before && a.now - start < 5000) a.run(1);
        if (a.now - start > worst) worst = a.now - start;
        a.run(37 + 53 * i % 400);
    }
    CHECK(worst <= 2 * cycleMs(a));
    // So does a command.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=3000"), "\"ok\":true"));
    uint32_t start = a.now;
    while (!t.starts && a.now - start < 5000) a.run(1);
    CHECK(t.starts == 1 && a.now - start <= 2 * cycleMs(a));
    // Racing: two passes a second for a minute, every tenth packet lost each
    // way. Every pass arrives, and none waits long.
    a.loseUpEvery = a.loseDownEvery = 10;
    uint32_t held = a.link.passCount();
    for (int i = 0; i < 120; ++i) {
        t.station.addPass((uint8_t)(i % 8), 20000 + i, 0);
        a.run(500);
        if (t.station.waiting() > 3) break;
    }
    CHECK(t.station.waiting() <= 3);
    a.loseUpEvery = a.loseDownEvery = 0;
    a.run(2000);
    CHECK(a.link.passCount() == held + 120 && t.station.waiting() == 0 && a.collisions == 0);
}

// Eight pilots across the line within 2 s: all in within a few cycles.
static void testStartBurst() {
    Timer t(12);
    Air a(&t, air::kModulation);
    a.run(3000);
    static const uint32_t kAt[] = {0, 200, 350, 600, 900, 1200, 1600, 1950};
    uint32_t start = a.now;
    for (unsigned i = 0; i < 8; ++i) {
        while (a.now - start < kAt[i]) a.run(1);
        t.station.addPass((uint8_t)i, 30000 + kAt[i], 0);
    }
    uint32_t last = a.now;
    while (a.link.passCount() < 8 && a.now - last < 5000) a.run(1);
    CHECK(a.link.passCount() == 8 && a.now - last <= 2 * cycleMs(a));
}

// A minute without the link at two passes a second: none lost.
static void testBlackout() {
    Timer t(13);
    Air a(&t, air::kModulation);
    a.run(3000);
    a.loseUp = true;
    for (int i = 0; i < 120; ++i) {
        t.station.addPass((uint8_t)(i % 8), 40000 + 500 * i, 0);
        a.run(500);
    }
    a.loseUp = false;
    a.run(30000);
    CHECK(t.station.dropped() == 0 && a.link.passCount() == 120 && t.station.waiting() == 0);
    CHECK(a.link.pass(120)->id == 120 && a.link.pass(1)->ms == 40000);
}

// The base station's radio follows a handset for ten minutes (a simulator)
// and a round runs on the timer meanwhile: the round and each of its passes
// are there soon afterwards, once and at their own times.
static void testAway() {
    Timer t(14);
    Air a(&t, air::kModulation);
    a.run(3000);
    CHECK(a.link.linkUp(a.now));
    a.away = true;
    a.link.radioLeaves();
    a.run(120000);
    CHECK(!a.link.linkUp(a.now) && a.link.roundCount() == 0);
    t.session.start(t.state.nowMs, 0);
    const uint32_t from = t.state.nowMs;
    for (int i = 0; i < 120; ++i) {
        a.run(2500);
        t.session.step(t.state.nowMs, 0, false);
        t.station.addPass((uint8_t)(i % 8), t.state.nowMs, 0);
    }
    t.session.stop(t.state.nowMs);
    a.run(180000);
    a.away = false;
    uint32_t back = a.now;
    while (!a.link.linkUp(a.now) && a.now - back < 10000) a.run(1);
    printf("  back after 10 min: link up in %u ms\n", (unsigned)(a.now - back));
    CHECK(a.now - back < 1500);
    while (a.link.passCount() < 120 && a.now - back < 60000) a.run(10);
    printf("  and 120 passes in %u ms\n", (unsigned)(a.now - back));
    CHECK(a.now - back < 30000);
    a.run(3000);
    CHECK(t.station.dropped() == 0 && a.link.passCount() == 120 && t.station.waiting() == 0);
    for (uint32_t i = 1; i <= 120; ++i)
        CHECK(a.link.pass(i)->id == i && a.link.pass(i)->ms == from + 2500 * i && a.link.pass(i)->seat == (i - 1) % 8);
    CHECK(a.link.raceCurrent() && a.link.roundCount() == 1 && a.link.round(0).startMs == from &&
          a.link.round(0).endMs > from && a.link.round(0).endMs == t.session.round(0).endMs);   // the format may end it
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=2000"), "\"ok\":true"));
    a.run(3000);
    CHECK(t.starts == 1);
}

// Nothing to do: a poll every kIdleGapMs, the link still up, and a command
// or the first pass as quick as before; a pass or a race keeps the pace fast.
static void testIdlePace() {
    Timer t(15);
    Air a(&t, air::kModulation);
    a.run(3000);
    uint32_t exchange = a.airMs(gate::kPollBytes) + Air::kTurnMs + a.airMs(lorapkt::kHeader + 6);
    CHECK(has(a.api("GET", "/api/state", ""), "\"idle\":false"));   // the seat reads were commands
    a.run(base::kBusyAfterCmdMs + 3000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"idle\":true"));
    // The last cycle may have carried a status, every fourth answer.
    uint32_t statusExchange = a.airMs(gate::kPollBytes) + Air::kTurnMs + a.airMs(gate::kStatusBytes);
    CHECK(a.link.pollCycleMs() >= base::kIdleGapMs + exchange - 2 &&
          a.link.pollCycleMs() <= base::kIdleGapMs + statusExchange + 60);
    // A lost reply now and then: the link stays up.
    a.loseDownEvery = 3;
    bool alwaysUp = true;
    for (int i = 0; i < 400; ++i) {
        a.run(50);
        alwaysUp = alwaysUp && a.link.linkUp(a.now);
    }
    a.loseDownEvery = 0;
    CHECK(alwaysUp);
    // A command goes out at once.
    a.run(2000);
    uint32_t start = a.now;
    CHECK(has(a.api("POST", "/api/cmd", "cmd=slot&seat=1&on=1&mhz=5800&t=900"), "\"ok\":true"));
    while (!t.slotSets && a.now - start < 5000) a.run(1);
    CHECK(t.slotSets == 1 && a.now - start <= 2 * cycleMs(a));
    a.run(base::kBusyAfterCmdMs + 3000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"idle\":true"));
    // The first pass waits at most an idle gap, and the pace is fast again.
    uint32_t worst = 0;
    for (int i = 0; i < 2; ++i) {
        uint32_t before = a.link.passCount();
        t.station.addPass(0, 60000 + i, 0);
        start = a.now;
        while (a.link.passCount() == before && a.now - start < 10000) a.run(1);
        if (a.now - start > worst) worst = a.now - start;
        a.run(3000);
    }
    CHECK(worst <= base::kIdleGapMs + 2 * cycleMs(a));
    CHECK(has(a.api("GET", "/api/state", ""), "\"idle\":false"));
    CHECK(a.link.pollCycleMs() < base::kIdleGapMs / 4);   // a short or a status reply, no idle gap
    // Five minutes after the last pass: idle again.
    a.run(base::kBusyAfterPassMs);
    CHECK(has(a.api("GET", "/api/state", ""), "\"idle\":true"));
    // A race keeps it fast, passes or not.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=1000"), "\"ok\":true"));
    a.run(base::kBusyAfterPassMs + base::kBusyAfterCmdMs);
    CHECK(has(a.api("GET", "/api/state", ""), "\"idle\":false"));
    CHECK(a.link.pollCycleMs() < base::kIdleGapMs / 4 && a.collisions == 0);
}

// A race start goes ahead of seat reads queued before it.
static void testStartBeforeSeatReads() {
    Timer t(14);
    Air a(&t, air::kModulation);
    a.run(3000);
    a.api("POST", "/api/cmd", "cmd=slot&seat=1&on=1&mhz=5800&t=900");
    a.api("POST", "/api/cmd", "cmd=slot&seat=2&on=1&mhz=5840&t=900");
    a.api("POST", "/api/cmd", "cmd=start&delay=3000");
    uint32_t start = a.now;
    while (!t.starts && a.now - start < 5000) a.run(1);
    CHECK(t.starts == 1 && t.slotSets <= 1 && a.now - start <= 3 * cycleMs(a));
}

// Passes and splits go by the timer's clock and the link alone: a UTC that is
// some ms off, as while its GPS sleeps, comes or goes changes no time of them.
static void testUtcMovesNoPass() {
    uint32_t local[3];
    for (int k = 0; k < 3; ++k) {
        Timer t(4321);
        Air a(&t);
        for (int s = 0; s < 20; ++s) {
            t.state.utcMs = k == 0 ? 0 : k == 1 ? 1797811200000ULL + s * 1000u : s % 3 ? 1797811200000ULL + s * 1000u + (s % 2 ? 10 : -10) : 0;
            a.run(1000);
        }
        CHECK(a.link.toLocalMs(60000, &local[k]));
    }
    CHECK(local[1] == local[0] && local[2] == local[0]);
}

// The timer's race session through the link: read when the status says it
// changed, set from the page, rounds in pages, a new session, GPS time.
static void testRaceSession() {
    Timer t(31);
    t.state.utcMs = 1797811200000ULL;
    Air a(&t);
    a.run(1500);
    std::string s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"race\":{\"session\":1,\"state\":\"idle\",\"next\":null,\"format\":{\"end_by\":\"laps\",\"laps\":3,"));
    CHECK(has(s, "\"rounds\":[]}") && has(s, "\"laprf\":{\"client\":false,\"race\":0}"));
    CHECK(a.link.raceCurrent());
    // UTC at timer.now, the time since the status added.
    CHECK(has(s, "\"utc\":1797811200") && has(s, "\"utc_from\":\"gps\""));

    // The format from the page, what is left out as the timer has it.
    int status;
    CHECK(has(a.api("POST", "/api/cmd", "cmd=format&laps=2&min_lap_ms=5000&auto=0&holeshot=0", &status),
              "\"ok\":true") && status == 200);
    // The longest refusal arrives whole.
    s = a.api("POST", "/api/cmd", "cmd=format&laps=99", &status);
    CHECK(has(s, "{\"ok\":false,\"error\":\"out of range") && has(s, "min_lap_ms 0-60000\"}") && status == 400);
    // An answer that does not fit is none, never a cut one.
    char small[64];
    size_t n = 1;
    CHECK(a.link.api("POST", "/api/cmd", "cmd=format&laps=99", a.now, small, sizeof small, &n) == 500 && n == 0);
    a.run(1000);
    CHECK(t.session.format().laps == 2 && !t.session.format().holeshot && t.session.format().minLapDs == 50);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"laps\":2,\"mins\":2,\"holeshot\":false") && a.link.raceCurrent());

    // A round: started with the format's random delay, read while it
    // runs, and again once it ended.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start"), "\"ok\":true"));
    a.run(500);
    CHECK(t.starts == 1 && t.lastDelay >= 2000 && t.lastDelay <= 5000);
    a.run(6000);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"state\":\"running\"") && has(s, "\"rounds\":[{\"n\":1,\"final\":false,\"end_by\":\"laps\",\"laps\":2"));
    CHECK(has(s, "\"end_ms\":null}]"));
    uint32_t start = t.session.current()->startMs;
    t.session.pass(0, start + 6000);
    t.session.pass(0, start + 12000);
    a.run(1000);
    CHECK(t.session.state() == racelogic::State::Idle);
    s = a.api("GET", "/api/state", "");
    char want[48];
    snprintf(want, sizeof want, "\"end_ms\":%lu}]", (unsigned long)(start + 12000));
    CHECK(has(s, "\"state\":\"idle\"") && has(s, want));

    // More rounds than a page holds, and a final.
    for (int i = 0; i < 6; ++i) {
        t.session.start(t.state.nowMs, 0);
        t.session.step(t.state.nowMs, 0, false);
        t.session.stop(t.state.nowMs + 10);
    }
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=0&final=1&laps=4"), "\"ok\":true"));
    a.run(3000);
    CHECK(t.session.roundCount() == 8 && a.link.roundCount() == 8 && a.link.raceCurrent());
    CHECK(a.link.round(7).final && a.link.round(7).laps == 4 && a.link.round(6).n == 7);
    a.api("POST", "/api/cmd", "cmd=stop");
    a.run(1000);

    // A new session: rounds from 1 again, none of the old ones shown.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=session"), "\"ok\":true"));
    a.run(1000);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"race\":{\"session\":2,") && has(s, "\"rounds\":[]}"));
    t.session.start(t.state.nowMs, 0);
    a.run(1000);
    CHECK(a.link.roundCount() == 1 && a.link.round(0).n == 1);

    // The GPS loses its lock: the time goes on.
    a.run(1000);
    t.state.utcMs = 0;
    t.session.stop(t.state.nowMs);
    int64_t before, after;
    CHECK(a.link.wall().utc(a.now, &before));
    a.run(3000);
    CHECK(a.link.wall().utc(a.now, &after) && after - before == 3000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"utc_from\":\"gps\""));
}

// The time of day from the page, when the timer has no GPS.
static void testPageTime() {
    Timer t(34);
    Air a(&t);
    a.run(1500);
    CHECK(has(a.api("GET", "/api/state", ""), "\"utc\":null,\"utc_from\":null"));
    int status;
    std::string s = a.api("GET", "/api/time", "", &status);
    unsigned long run;
    long long now;
    CHECK(status == 200 && sscanf(s.c_str(), "{\"run\":%lu,\"now\":%lld,", &run, &now) == 2);
    a.run(4000);
    char f[160];
    snprintf(f, sizeof f, "run=%lu&now=%lld&utc=1797940800000&rtt=20&tz=60", run, now);
    CHECK(has(a.api("POST", "/api/time", f, &status), "\"utc\":1797940804000,") && status == 200);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"utc\":1797940804000,\"utc_from\":\"page\""));
    int64_t local;
    CHECK(a.link.localTime(&local) && local == 1797940804000 + 3600000);
    // The timer starts again: this clock goes on, and so does the time.
    Timer t2(35);
    a.timer = &t2;
    a.run(5000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"utc\":1797940809000,"));
    // The timer has it from a time server: over the page's, which stays out.
    t2.state.utcMs = 1797940809050ULL;
    t2.state.utcNtp = true;
    a.run(1500);
    CHECK(has(a.api("GET", "/api/state", ""), "\"utc_from\":\"ntp\""));
    CHECK(has(a.api("GET", "/api/time", ""), "\"from\":\"ntp\",\"error_ms\":150,"));
    snprintf(f, sizeof f, "run=%lu&now=%lld&utc=1797940800000&rtt=20&tz=60", run, now);
    CHECK(has(a.api("POST", "/api/time", f, &status), "\"from\":\"ntp\"") && status == 200);
    // A page with another time is told so, and its answer is not this one's.
    snprintf(f, sizeof f, "run=%lu&now=%lld&utc=1797940000000&rtt=20&tz=60", run, now);
    CHECK(has(a.api("POST", "/api/time", f, &status), "\"refused\":true") && status == 409);
    // The GPS gets its lock: its time is the one.
    t2.state.utcMs = 1797940811000ULL;
    t2.state.utcNtp = false;
    a.run(1500);
    CHECK(has(a.api("GET", "/api/state", ""), "\"utc_from\":\"gps\""));

    // The base station's clock turns over after 49 days: the time does not.
    base::Link link;
    char out[256];
    size_t n;
    CHECK(link.api("POST", "/api/time", "run=0&now=4294967290&utc=1797940800000&rtt=20&tz=60", UINT32_MAX - 5, out, sizeof out, &n) == 200);
    CHECK(link.api("GET", "/api/time", "", 4000, out, sizeof out, &n) == 200);
    CHECK(has(out, "\"now\":4294971296,\"utc\":1797940804006,"));
}

// A LapRF client's race at the base station: refused own starts, and the
// page sees it.
static void testLapRFRace() {
    Timer t(32);
    Air a(&t);
    a.run(1000);
    a.link.setLapRF(true, 2);
    CHECK(has(a.api("GET", "/api/state", ""), "\"laprf\":{\"client\":true,\"race\":2}"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start"), "LiveTime"));
    CHECK(a.link.busy(a.now) && strstr(a.link.raceHold(), "LiveTime"));
    a.link.setLapRF(true, 0);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=0"), "\"ok\":true"));
}

// A timer from before the race session: no `race`, no format or session
// commands, and starts as before.
static void testOlderTimer() {
    Timer t(33);
    t.older = true;
    Air a(&t);
    a.run(1500);
    std::string s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"race\":null") && has(s, "\"utc\":null") && has(s, "\"slots\":[{"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=format&laps=2"), "not known"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=session"), "older firmware"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&final=1&laps=2"), "older firmware"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start"), "\"ok\":true"));
    a.run(500);
    CHECK(t.starts == 1 && t.lastDelay >= 2000 && t.lastDelay <= 5000 && a.link.failedCommands() == 0);
}

// The LapRF bridge's passes (laprf_bridge.h): those made since the client
// connected, each once, also after an outage longer than 10 s, a client that
// connects again, and a timer restart.
struct Fed {
    uint8_t seat;
    uint32_t ageMs;
};
static void testBridgePasses() {
    Timer t(41);
    Air a(&t);
    bridge::PassFeed feed;
    std::vector<Fed> got;
    auto take = [&]() { feed.feed(a.link, a.now, true, [&](uint8_t seat, uint32_t age, uint16_t) { return got.push_back({seat, age}), true; }); };
    a.run(500);
    t.station.addPass(0, t.state.nowMs - 100, 900);   // before the client connected: not its
    a.run(300);
    feed.connected(a.now);
    take();
    CHECK(got.empty() && feed.skipped() == 1);
    t.station.addPass(1, t.state.nowMs, 900);
    a.run(300);
    take();
    CHECK(got.size() == 1 && got[0].seat == 1 && got[0].ageMs < 300);

    // An outage of 15 s in a heat: the laps come late, at their own times.
    a.loseDown = true;
    uint32_t lapAt = t.state.nowMs;
    t.station.addPass(2, lapAt, 900);
    a.run(5000);
    t.station.addPass(2, t.state.nowMs, 900);
    a.run(10000);
    take();
    CHECK(got.size() == 1);
    a.loseDown = false;
    a.run(2000);   // longer than the base station's polls apart while the link is down
    take();
    CHECK(got.size() == 3 && got[1].seat == 2 && got[2].seat == 2);
    CHECK(got.size() == 3 && got[1].ageMs >= 16900 && got[1].ageMs <= 17100 && got[1].ageMs - got[2].ageMs == 5000);

    // The client connects again: nothing twice, only what is made after.
    feed.connected(a.now);
    take();
    CHECK(got.size() == 3);
    t.station.addPass(3, t.state.nowMs, 900);
    a.run(300);
    take();
    CHECK(got.size() == 4 && got[3].seat == 3);

    // The timer restarts: the pass from before that is here is reported too.
    t.station.addPass(4, t.state.nowMs, 900);   // at the base, not yet fed when the timer restarts
    a.run(300);
    Timer t2(42);
    a.timer = &t2;
    a.run(500);
    t2.station.addPass(5, t2.state.nowMs, 900);
    a.run(500);
    take();
    CHECK(got.size() == 6 && got[4].seat == 4 && got[5].seat == 5 && feed.skipped() == 1 && feed.lost() == 0);
    CHECK(got.size() == 6 && got[4].ageMs >= 1250 && got[4].ageMs <= 1350);
}

// When the timer hears of the client's race: on a change and, while it
// runs, on each timer start and every kTellRaceAgainMs; never before a
// timer is heard.
static void testBridgeRace() {
    CHECK(bridge::clientsPass(5, 0xFFFFFFF0u) && !bridge::clientsPass(0xFFFFFFF0u, 5));   // across the wrap
    bridge::RaceTeller t;
    CHECK(!t.due(0, 7, 1000));   // nothing to say yet
    CHECK(!t.due(2, 0, 1000));   // no timer heard
    CHECK(t.due(2, 7, 1000));
    t.told(2, 7, 1000);
    CHECK(!t.due(2, 7, 1000 + bridge::kTellRaceAgainMs - 1));
    CHECK(t.due(2, 7, 1000 + bridge::kTellRaceAgainMs));
    t.told(2, 7, 1000 + bridge::kTellRaceAgainMs);
    CHECK(t.due(2, 8, 32000));   // a timer start: it knows of no race
    t.told(2, 8, 32000);
    CHECK(t.due(0, 8, 33000));   // the stop
    t.told(0, 8, 33000);
    CHECK(!t.due(0, 8, 33000 + 10 * bridge::kTellRaceAgainMs));
    CHECK(!t.due(0, 9, 40000));   // a timer start with no race: nothing to say
}

// A base station that starts (or comes back after a long outage) reads the
// whole session again; rounds that changed meanwhile are read anew.
static void testRaceRebuild() {
    Timer t(34);
    for (int i = 0; i < 5; ++i) {
        t.session.start(1000 + i * 100, 0);
        t.session.step(1000 + i * 100, 0, false);
        t.session.stop(1050 + i * 100);
    }
    Air a(&t);   // a base station just started
    a.run(3000);
    CHECK(a.link.raceCurrent() && a.link.roundCount() == 5 && a.link.round(4).n == 5 && a.link.round(4).endMs == 1450);
    // A long outage: a round starts and ends, another starts.
    a.loseDown = true;
    t.session.start(t.state.nowMs, 0);
    t.session.step(t.state.nowMs, 0, false);
    t.session.stop(t.state.nowMs + 500);
    t.session.start(t.state.nowMs + 1000, 0);
    a.run(20000);
    CHECK(a.link.roundCount() == 5);
    a.loseDown = false;
    a.run(3000);
    CHECK(a.link.raceCurrent() && a.link.roundCount() == 7 && a.link.round(5).endMs && a.link.round(6).n == 7 &&
          !a.link.round(6).endMs);
}

// Auto-start counting down holds back a firmware update, with the reason.
static void testAutoStartHold() {
    Timer t(35);
    Air a(&t);
    a.run(1500);
    CHECK(!a.link.raceHold());
    CHECK(has(a.api("POST", "/api/cmd", "cmd=format&auto=60&laps=1&holeshot=0&min_lap_ms=0"), "\"ok\":true"));
    a.run(1000);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=0"), "\"ok\":true"));
    a.run(1000);
    CHECK(a.link.raceHold() && strstr(a.link.raceHold(), "race is running"));
    t.session.pass(0, t.state.nowMs);   // the one lap: the round ends
    t.state.race = gate::kRaceStopped;  // as race::snapshot() then says
    a.run(1500);
    CHECK(t.session.state() == racelogic::State::Waiting && a.link.raceHold() &&
          strstr(a.link.raceHold(), "auto-start"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=stop"), "\"ok\":true"));
    a.run(1500);
    CHECK(t.session.state() == racelogic::State::Idle && !a.link.raceHold());
}

// Stop, then forget the rounds a few seconds later: both reach the timer.
static void testStopThenClear() {
    Timer t(36);
    Air a(&t);
    a.run(1500);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=0"), "\"ok\":true"));
    a.run(12000);
    CHECK(t.session.state() == racelogic::State::Running);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=stop"), "\"ok\":true"));
    a.run(3000);
    CHECK(t.session.state() == racelogic::State::Idle && t.session.roundCount() == 1);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=session"), "\"ok\":true"));
    a.run(3000);
    CHECK(t.session.id() == 2 && t.session.roundCount() == 0);
    std::string s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"race\":{\"session\":2,\"state\":\"idle\"") && has(s, "\"rounds\":[]"));

    // While a round runs, a clear or a format change is refused at once,
    // also just after the start, before the timer has said so; after a
    // stop it goes, in order.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=0"), "\"ok\":true"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=session"), "stop it first"));
    a.run(2000);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=format&laps=2"), "stop it first"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=stop"), "\"ok\":true"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=session"), "\"ok\":true"));
    a.run(2000);
    CHECK(t.session.id() == 3 && t.session.roundCount() == 0);
    // A clear queued before a start runs first.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=format&laps=2"), "\"ok\":true"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=0"), "\"ok\":true"));
    a.run(2000);
    CHECK(t.session.format().laps == 2 && t.session.roundCount() == 1);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=stop"), "\"ok\":true"));
    a.run(1000);
}

// A page command the timer never confirms stays reported until one of its
// kind goes through, whatever the link reads meanwhile.
static void testLostCommand() {
    Timer t(37);
    Air a(&t);
    a.run(1500);
    a.loseUp = true;   // the timer hears nothing
    CHECK(has(a.api("POST", "/api/cmd", "cmd=session"), "\"ok\":true"));
    a.run(base::kCmdPatienceMs + 1000);
    a.loseUp = false;
    t.session.start(t.state.nowMs, 0);   // a change: the link reads the session again
    t.session.step(t.state.nowMs, 0, false);
    t.session.stop(t.state.nowMs + 10);
    a.run(3000);
    CHECK(a.link.raceCurrent() && a.link.roundCount() == 1 && t.session.id() == 1);
    std::string s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"error\":\"the timer did not confirm forgetting the rounds\"") && has(s, "\"failed\":1"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=stop"), "\"ok\":true"));   // another kind
    a.run(1000);
    CHECK(has(a.api("GET", "/api/state", ""), "forgetting the rounds"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=session"), "\"ok\":true"));
    a.run(1000);
    CHECK(t.session.id() == 2 && has(a.api("GET", "/api/state", ""), "\"error\":null"));
}

// While a newly started round is being fetched in two polls (header, then the
// round itself), /api/state never pairs a busy state with an empty or older
// round list.
static void testRaceAtomicSnapshot() {
    Timer t(38);
    Air a(&t, air::kModulation);
    a.run(3000);
    CHECK(a.link.raceCurrent() && a.link.roundCount() == 0);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=3000"), "\"ok\":true"));
    bool sawStaged = false, badSnapshot = false;
    for (int i = 0; i < 200; ++i) {
        a.run(10);
        std::string s = a.api("GET", "/api/state", "");
        if (s.find("\"state\":\"staged\"") != std::string::npos) {
            sawStaged = true;
            if (s.find("\"rounds\":[]") != std::string::npos || s.find("\"n\":1,") == std::string::npos)
                badSnapshot = true;
        }
    }
    CHECK(sawStaged && !badSnapshot && a.link.roundCount() == 1);
    // Cancel round 1, run and finish a round, then start round 2: never expose
    // state=staged with only round 1.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=stop"), "\"ok\":true"));
    a.run(2000);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=0"), "\"ok\":true"));
    a.run(2000);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=stop"), "\"ok\":true"));
    a.run(2000);
    CHECK(a.link.roundCount() == 1 && a.link.round(0).endMs != 0);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=3000"), "\"ok\":true"));
    bool sawStaged2 = false;
    for (int i = 0; i < 200; ++i) {
        a.run(10);
        std::string s = a.api("GET", "/api/state", "");
        if (s.find("\"state\":\"staged\"") != std::string::npos) {
            sawStaged2 = true;
            if (s.find("\"n\":2,") == std::string::npos) badSnapshot = true;
        }
    }
    CHECK(sawStaged2 && !badSnapshot && a.link.roundCount() == 2);
}

// The page's pass detection on the base station: read from the timer, set
// there, and read again only when it changes.
static void testDetect() {
    Timer t(21);
    Air a(&t);
    std::string s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"detect\":null"));
    int status;
    a.api("POST", "/api/cmd", "cmd=detect&sens=800", &status);
    CHECK(status == 400);
    laprf::PassFinder::Pass found;   // one reading, so seat 1 has levels
    t.detector.sample(0, 500, 1000000, 1000, &found);
    CHECK(t.state.slots[0].threshold == 1000);
    a.run(1500);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"detect\":{\"mode\":\"manual\",\"linked\":true,\"adapt\":true,\"sens\":512,\"drop\":160,"
               "\"seats\":[{\"state\":\"ok\",\"held\":0,\"own\":false"));
    CHECK(has(s, "{\"state\":null,\"held\":0"));
    CHECK(has(s, "\"enter\":1000") && has(s, "\"cal\":\"idle\""));   // the seat's own threshold, not rounded
    CHECK(t.detectReads == 2);
    a.run(5000);
    CHECK(t.detectReads == 2);   // nothing changed
    // Auto: no level starts a pass until it has learned, and it holds two back so far.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=detect&mode=auto"), "\"ok\":true"));
    a.run(1500);
    for (int ms = 2000; ms < 11000; ms += 2) {   // a strong hump, then a weak one
        const int level = ms > 4000 && ms < 4400 ? 2800 : ms > 8000 && ms < 8400 ? 1600 : 500;
        CHECK(!t.detector.sample(0, (uint16_t)level, (uint64_t)ms * 1000, 1000, &found));
    }
    a.run(1500);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"mode\":\"auto\"") && has(s, "[{\"state\":\"learning\",\"held\":2,") && has(s, "\"enter\":null,\"exit\":null"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=detect&mode=tuned&sens=800&drop=320"), "\"ok\":true"));
    a.run(1500);
    CHECK(t.detector.shared().sens == 800 && t.detector.common().drop == 320);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"sens\":800,\"drop\":320") && has(s, "\"error\":null"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=detect&seat=0&own=1&peak=2000"), "\"ok\":true"));
    a.run(1500);
    t.detector.sample(0, 500, 11000000, 1000, &found);
    a.run(1500);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"linked\":false") && has(s, "[{\"state\":\"ok\",\"held\":0,\"own\":true") && has(s, "\"mode\":\"tuned\"") && has(s, "\"peak\":2000"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=calibrate&seat=all&step=fly"), "\"ok\":true"));
    a.run(800);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"cal\":\"fly\""));
    a.api("POST", "/api/cmd", "cmd=calibrate&seat=1&step=fly", &status);   // seat 2 is off
    CHECK(status == 400);
    // Not during a race, but one under way can be cancelled, and settings changed.
    const char* const steps[] = {"cmd=calibrate&seat=0&step=fly", "cmd=detect&mode=auto"};
    a.link.setLapRF(true, 2);
    for (const char* step : steps) CHECK(has(a.api("POST", "/api/cmd", step), "LiveTime runs a race"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=calibrate&seat=0&step=cancel"), "\"ok\":true"));
    a.link.setLapRF(false, 0);
    a.api("POST", "/api/cmd", "cmd=start&delay=3000");
    for (const char* step : steps) CHECK(has(a.api("POST", "/api/cmd", step), "a round is staged or runs"));
    a.run(1500);
    for (const char* step : steps) CHECK(has(a.api("POST", "/api/cmd", step), "a round is staged or runs"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=calibrate&seat=0&step=cancel"), "\"ok\":true"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=detect&sens=640"), "\"ok\":true"));
    a.run(1500);
    CHECK(t.detector.shared().sens == 640);
    a.api("POST", "/api/cmd", "cmd=stop");
    a.run(1500);
    CHECK(has(a.api("POST", "/api/cmd", steps[0]), "\"ok\":true"));
}

// The search for a channel: started here, followed until it is over.
static void testFind() {
    Timer t(24);
    Air a(&t);
    CHECK(has(a.api("GET", "/api/state", ""), "\"find\":null"));
    int status;
    a.api("POST", "/api/cmd", "cmd=find&on=1", &status);
    CHECK(status == 400);   // not known yet to be able to
    a.run(1500);
    CHECK(has(a.api("GET", "/api/state", ""), "\"find\":{\"n\":0,\"state\":\"off\",\"left\":0,\"signals\":[]}"));
    a.run(3000);
    CHECK(t.findReads == 0);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=find&on=1"), "\"ok\":true"));
    CHECK(has(a.api("GET", "/api/state", ""), "\"find\":{\"n\":0,\"state\":\"searching\",\"left\":60"));   // at once
    a.run(1500);
    CHECK(t.state.find.state == find::State::Searching && t.findReads >= 1);
    t.state.find.state = find::State::Found;
    t.state.find.count = 1;
    t.state.find.signals[0] = {5768, 33};
    t.state.find.left = 50;
    a.run(1500);
    CHECK(has(a.api("GET", "/api/state", ""),
              "\"find\":{\"n\":1,\"state\":\"found\",\"left\":50,\"signals\":[{\"mhz\":5769,\"db\":33,\"also\":[5760,5765,5771]}]}"));
    // Over: what was found stays, and it is read no more.
    t.state.find.left = 0;
    a.run(1500);
    int reads = t.findReads;
    a.run(5000);
    CHECK(t.findReads == reads && has(a.api("GET", "/api/state", ""), "\"found\",\"left\":0"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=find&on=0"), "\"ok\":true"));
    CHECK(has(a.api("GET", "/api/state", ""), "\"find\":{\"n\":1,\"state\":\"off\""));
    a.run(1500);
    CHECK(t.state.find.state == find::State::Off);
    // The next one: searching at once, a new n when the timer has begun it.
    a.api("POST", "/api/cmd", "cmd=find&on=1");
    CHECK(has(a.api("GET", "/api/state", ""), "\"find\":{\"n\":1,\"state\":\"searching\""));
    a.run(1500);
    CHECK(has(a.api("GET", "/api/state", ""), "\"find\":{\"n\":2,\"state\":\"searching\""));
    a.api("POST", "/api/cmd", "cmd=find&on=0");
    a.run(1500);
    // Not during a race.
    a.link.setLapRF(true, 2);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=find&on=1"), "LiveTime runs a race"));
    a.link.setLapRF(false, 0);
    a.api("POST", "/api/cmd", "cmd=start&delay=3000");
    CHECK(has(a.api("POST", "/api/cmd", "cmd=find&on=1"), "a round is staged or runs"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=find&on=0"), "\"ok\":true"));
}

// Who flies: read when the timer says that somebody came or went, also at the
// idle pace, and now and then.
static void testHeard() {
    Timer old(24);
    old.older = true;
    Air b(&old);
    b.run(3000);
    CHECK(has(b.api("GET", "/api/state", ""), "\"air\":null"));
    CHECK(has(b.api("POST", "/api/cmd", "cmd=listen&on=1"), "older firmware"));
    Timer t(24);
    Air a(&t);
    CHECK(has(a.api("GET", "/api/state", ""), "\"air\":null"));
    a.run(3000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"air\":{\"on\":false,\"heard\":[]}") && !t.heardReads);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=listen"), "need on"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=listen&on=1"), "\"ok\":true"));
    a.run(3000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"air\":{\"on\":true,\"heard\":[]}") && t.heardReads == 1);
    a.run(70000);   // idle by now
    CHECK(!a.link.failed(gate::kCmdListen) && t.heardReads >= 4 && t.heardReads <= 5);
    const uint32_t came = t.state.nowMs - t.state.nowMs % 2000 - 4000;
    t.state.heard.count = 2;
    t.state.heard.items[0] = {5768, 33, 0, came};
    t.state.heard.items[1] = {5362, 70, 7, came + 2000};
    ++t.state.heard.changes;
    a.run(6000);
    const std::string now = a.api("GET", "/api/state", "");
    const size_t at = now.find("\"air\"");
    unsigned ago = 99;
    CHECK(at != std::string::npos && sscanf(now.c_str() + at, "\"air\":{\"on\":true,\"heard\":[{\"mhz\":5769,\"db\":33,\"ago\":%u", &ago) == 1 && ago <= 6);
    char rest[80];
    snprintf(rest, sizeof rest, "\"since\":%lu,\"also\":[5760,5765,5771]},{\"mhz\":5362,\"db\":63,", (unsigned long)came);
    CHECK(has(now, rest));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=listen&on=0"), "\"ok\":true"));
    a.run(3000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"air\":{\"on\":false,\"heard\":[]}"));
    const int reads = t.heardReads;
    a.run(30000);
    CHECK(t.heardReads == reads);
}

// While what the detector shows changes all the time, it is read again and
// again: a pass never waits for that.
static void testPassBeforeDetect() {
    Timer t(23);
    Air a(&t, air::kModulation);
    a.run(8000);
    int reads = t.detectReads;
    uint32_t worst = 0;
    for (int i = 0; i < 20; ++i) {
        detect::Settings moved;
        moved.sens = (uint16_t)(1600 + 16 * i);
        t.detector.setShared(moved);
        a.run(50 * (uint32_t)(i % 8));
        uint32_t from = a.now, had = a.link.passCount();
        t.station.addPass(0, t.state.nowMs, 900);
        while (a.link.passCount() == had && a.now - from < 9000) a.run(1);
        if (a.now - from > worst) worst = a.now - from;
        a.run(1500);
    }
    CHECK(t.detectReads > reads + 20 && worst < 1200);
    a.run(3000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"sens\":1904"));   // the last one
}

// What the detector shows changes again between the status that told of it and
// the read, at every point of that: it is read, and the timer's status goes on
// coming. And with a change for each answer the status still has its turn.
static void testDetectChangesWhileRead() {
    Timer t(24);
    Air a(&t);
    a.run(3000);
    detect::Settings moved;
    for (uint32_t between = 0; between <= 1500; between += 25) {
        moved.sens = (uint16_t)(640 + between / 25 * 16);
        t.detector.setShared(moved);
        a.run(between);
        moved.sens += 512;
        t.detector.setShared(moved);
        a.run(3000);
        t.state.power.batMv.set((uint16_t)(3000 + between / 25 * 20));
        a.run(12000);   // at rest every fourth answer is one
        const std::string s = a.api("GET", "/api/state", "");
        CHECK(has(s, ("\"sens\":" + std::to_string(moved.sens)).c_str()) && has(s, "\"cmd\":{\"pending\":0"));
        CHECK(has(s, ("\"bat_mv\":" + std::to_string(3000 + between / 25 * 20)).c_str()));
    }
    for (unsigned i = 0; i < 400; ++i) {
        moved.sens = i % 2 ? 960 : 1600;
        t.detector.setShared(moved);
        a.run(20);
        if (i == 100) t.state.power.batMv.set(3600);
    }
    CHECK(has(a.api("GET", "/api/state", ""), "\"bat_mv\":3600"));
}

// A timer from before pass detection: the page is told there is none.
static void testDetectOlderTimer() {
    Timer t(22);
    t.older = true;
    Air a(&t);
    a.run(1500);
    std::string s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"detect\":null") && t.detectReads == 0);
}

// A session with n ended rounds, numbered 1 to n.
static void fillSession(Timer& t, unsigned n) {
    for (unsigned i = 0; i < n; ++i) {
        t.session.start(1000 + i * 100, 0);
        t.session.step(1000 + i * 100, 0, false);
        t.session.stop(1050 + i * 100);
    }
}

static bool sameRounds(const Air& a, const Timer& t) {
    if (!a.link.raceCurrent() || a.link.roundCount() != t.session.roundCount()) return false;
    for (unsigned i = 0; i < a.link.roundCount(); ++i)
        if (a.link.round(i).n != t.session.round(i).n || a.link.round(i).startMs != t.session.round(i).startMs ||
            a.link.round(i).endMs != t.session.round(i).endMs)
            return false;
    return true;
}

// With every place taken, a new round pushes the oldest out: only what is
// new is read, not all of them, and a pass never waits for the reads.
static void testFullSession() {
    for (unsigned held : {5u, 31u, 32u}) {
        Timer t(60);
        fillSession(t, held);
        Air a(&t, air::kModulation);
        a.run(15000);
        CHECK(sameRounds(a, t));
        CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=2000"), "\"ok\":true"));
        a.run(1500);
        CHECK(sameRounds(a, t) && t.session.state() == racelogic::State::Staging);
        uint32_t worst = 0;
        for (int i = 0; i < 10; ++i) {
            uint32_t from = a.now, had = a.link.passCount();
            t.station.addPass(0, t.state.nowMs, 900);
            while (a.link.passCount() == had && a.now - from < 9000) a.run(1);
            if (a.now - from > worst) worst = a.now - from;
            a.run(350);
        }
        if (worst >= 1200) printf("  %u rounds held: a pass waited %u ms\n", held, (unsigned)worst);
        CHECK(worst < 1200);
        a.run(3000);
        CHECK(sameRounds(a, t));
    }
}

// A pass made while the base station reads a whole session comes first.
static void testPassBeforeSession() {
    Timer t(61);
    fillSession(t, 32);
    Air a(&t, air::kModulation);
    while (!a.link.linkUp(a.now)) a.run(1);
    a.run(1200);   // the seats, then the session's reads begin
    CHECK(!a.link.raceCurrent());
    uint32_t from = a.now;
    t.station.addPass(3, t.state.nowMs, 900);
    while (!a.link.passCount() && a.now - from < 9000) a.run(1);
    CHECK(a.now - from < 1200 && !a.link.raceCurrent());
    a.run(15000);
    CHECK(sameRounds(a, t));
}

// A start called off gives its place back, but the oldest round is gone: the
// base station shows the rounds the timer holds, the newest included.
static void testCalledOffWhenFull() {
    for (uint32_t after : {500u, 1500u, 3500u, 4500u}) {
        Timer t(62);
        fillSession(t, 32);
        Air a(&t, air::kModulation);
        a.run(15000);
        a.api("POST", "/api/cmd", "cmd=start&delay=5000");
        a.run(after);
        a.api("POST", "/api/cmd", "cmd=stop");
        a.run(5000);
        CHECK(t.session.roundCount() == 31 && sameRounds(a, t));
    }
}

// What the timer refuses is reported with its reason, until one of the same
// kind goes through; a refusal from before is not taken for a new one.
static void testRefused() {
    Timer t(63);
    Air a(&t);
    a.run(1500);
    t.lapRF = 2;   // told by a base station that has restarted since
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=0"), "\"ok\":true"));
    a.run(500);
    CHECK(t.session.roundCount() == 0);
    CHECK(has(a.api("GET", "/api/state", ""), "\"error\":\"the timer refused the race start: LiveTime runs a race\""));
    a.api("POST", "/api/cmd", "cmd=format&laps=2");
    a.run(500);
    CHECK(has(a.api("GET", "/api/state", ""), "refused the race start"));
    t.lapRF = 0;
    a.api("POST", "/api/cmd", "cmd=start&delay=0");
    a.run(500);
    CHECK(t.session.roundCount() == 1 && has(a.api("GET", "/api/state", ""), "\"error\":null"));
    a.api("POST", "/api/cmd", "cmd=stop");
    a.run(500);

    // A round the timer staged itself, not told yet: the clear is refused there.
    a.run(1000);
    t.session.start(t.state.nowMs, 5000);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=session"), "\"ok\":true"));
    a.run(500);
    CHECK(has(a.api("GET", "/api/state", ""), "refused forgetting the rounds: a round is staged or runs"));

    // A base station started later knows nothing of it.
    Air b(&t);
    b.run(1500);
    CHECK(has(b.api("GET", "/api/state", ""), "\"error\":null"));

    // The 5.8 GHz receiver, as the timer says it.
    CHECK(has(b.api("GET", "/api/state", ""), "\"receiver_stopped\":null"));
    CHECK(has(b.api("GET", "/api/state", ""), "\"resting\":false"));
    t.state.receiverStopped.set(true);
    t.state.resting = true;
    b.run(1500);
    CHECK(has(b.api("GET", "/api/state", ""), "\"receiver_stopped\":true"));
    CHECK(has(b.api("GET", "/api/state", ""), "\"resting\":true"));
}

// The base station starts again while pilots fly: the timer gives it the
// passes it still keeps, also those the base station had before, and nothing
// is called lost. What the timer had to drop is counted.
static void testBaseRestart() {
    Timer t(64);
    Air a(&t);
    a.run(1500);
    for (int i = 0; i < 20; ++i) {
        t.station.addPass((uint8_t)(i % 8), t.state.nowMs, 900);
        a.run(100);
    }
    CHECK(a.link.passCount() == 20);
    Air b(&t);
    b.now = a.now;
    t.station.addPass(1, t.state.nowMs, 900);   // made while it was away
    b.run(3000);
    CHECK(b.link.passCount() == 21 && b.link.pass(1)->id == 1 && b.link.pass(21)->id == 21);
    CHECK(has(b.api("GET", "/api/state", ""), "\"gaps\":0,\"lost_passes\":0"));

    // Away for more passes than the timer keeps: the oldest are lost.
    b.loseUp = true;
    for (unsigned i = 0; i < gate::Station::kKept + 7; ++i) t.station.addPass(0, t.state.nowMs, 900);
    b.run(100);
    b.loseUp = false;
    b.run(9000);
    CHECK(has(b.api("GET", "/api/state", ""), "\"gaps\":1,\"lost_passes\":7"));

    // A base station started after that cannot know who got them.
    Air c(&t);
    c.now = b.now;
    c.run(9000);
    CHECK(c.link.passCount() == gate::Station::kKept && c.link.lostPasses() == 0);

    // A timer that starts again while the base station runs counts from 1.
    Timer t2(65);
    for (unsigned i = 0; i < gate::Station::kKept + 3; ++i) t2.station.addPass(0, 1000, 900);
    c.timer = &t2;
    c.run(9000);
    CHECK(c.link.lostPasses() == 3);
}

// The timer's restart from the page: not while a race runs, and a timer that
// does not know the command says so.
static void testRestartCommand() {
    Timer t(66);
    Air a(&t);
    a.run(1500);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=restart"), "\"ok\":true"));
    a.run(500);
    CHECK(t.restarts == 1 && has(a.api("GET", "/api/state", ""), "\"error\":null"));
    a.link.setLapRF(true, 2);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=restart"), "LiveTime"));
    a.link.setLapRF(true, 0);
    t.knowsRestart = false;
    a.api("POST", "/api/cmd", "cmd=restart");
    a.run(500);
    CHECK(has(a.api("GET", "/api/state", ""), "refused the restart: its firmware does not know the command"));

    // It restarts and nobody hears it say so: once is enough.
    t.knowsRestart = true;
    a.loseDown = true;
    a.api("POST", "/api/cmd", "cmd=restart");
    a.run(500);
    CHECK(t.restarts == 2);
    Timer again(67);
    a.timer = &again;
    a.run(500);
    a.loseDown = false;
    a.run(3000);
    CHECK(a.link.boot() == 67 && again.restarts == 0 && a.link.failedCommands() == 1);
}

// A LapRF client sets every seat at once over a link that loses a fifth of
// the packets each way: each change is asked again until the timer has it.
static void testBridgeSeats() {
    for (unsigned seed = 1; seed <= 20; ++seed) {
        Timer t(67);
        Air a(&t, air::kModulation);
        a.loss = 20;
        a.rnd = seed * 7919;
        gate::Slot mine[gate::kSeats];   // the LapRF core's seats
        bridge::SeatSync sync;
        auto run = [&](uint32_t ms) {
            for (uint32_t i = 0; i < ms; ++i) {
                a.run(1);
                sync.run(a.link, a.now, [&](unsigned s) { return bridge::Seat{mine[s].on, mine[s].mhz, mine[s].threshold, -1}; },
                         [&](unsigned s, const gate::Slot& g) { mine[s] = g; });
            }
        };
        run(20000);
        CHECK(mine[0].on && mine[0].mhz == 5658);   // the timer's
        for (unsigned s = 0; s < gate::kSeats; ++s) mine[s] = {true, (uint16_t)(5700 + 20 * s), 1500};
        run(40000);
        unsigned right = 0;
        for (unsigned s = 0; s < gate::kSeats; ++s)
            right += t.state.slots[s].on && t.state.slots[s].mhz == 5700 + 20 * s && mine[s].mhz == 5700 + 20 * s;
        CHECK(right == gate::kSeats && sync.undone() == 0);
        // A change on the timer reaches the client.
        t.state.slots[2].mhz = 5800;
        run(15000);
        CHECK(mine[2].mhz == 5800);
    }
}

// The link is gone for a while, the timer restarts meanwhile, and a change
// the timer takes but does not make is undone and counted.
static void testBridgeSeatsOutage() {
    Timer t(68);
    Air a(&t);
    gate::Slot mine[gate::kSeats];
    bridge::SeatSync sync;
    auto run = [&](uint32_t ms) {
        for (uint32_t i = 0; i < ms; ++i) {
            a.run(1);
            sync.run(a.link, a.now, [&](unsigned s) { return bridge::Seat{mine[s].on, mine[s].mhz, mine[s].threshold, -1}; },
                     [&](unsigned s, const gate::Slot& g) { mine[s] = g; });
        }
    };
    run(3000);
    a.loseUp = true;
    mine[5] = {true, 5880, 1200};
    run(20000);
    Timer t2(69);   // the seats are the timer's saved ones, as before
    a.timer = &t2;
    a.loseUp = false;
    run(10000);
    CHECK(t2.state.slots[5].on && t2.state.slots[5].mhz == 5880 && mine[5].mhz == 5880);
    t2.stuckSeats = true;
    mine[6] = {true, 5860, 1200};
    run(15000);
    CHECK(!mine[6].on && sync.undone() == 1);
    mine[7] = {true, 100, 1200};   // no such channel: undone without asking
    int sets = t2.slotSets;
    run(200);
    CHECK(!mine[7].on && sync.undone() == 2 && t2.slotSets == sets);
}

// All eight seats set at the client while the timer restarts, before it is
// first heard, and while an update has it: none is lost.
static void testBridgeSeatsNotLost() {
    for (int kind = 0; kind < 7; ++kind) {
        Timer t(68), t2(69), t3(73);
        Air a(&t);
        gate::Slot mine[gate::kSeats];
        bridge::SeatSync sync;
        auto run = [&](uint32_t ms) {
            for (uint32_t i = 0; i < ms; ++i) {
                a.run(1);
                sync.run(a.link, a.now, [&](unsigned s) { return bridge::Seat{mine[s].on, mine[s].mhz, mine[s].threshold, -1}; },
                         [&](unsigned s, const gate::Slot& g) { mine[s] = g; });
            }
        };
        auto setAll = [&] {
            for (unsigned s = 0; s < gate::kSeats; ++s) mine[s] = {true, (uint16_t)(5700 + 20 * s), 1500};
        };
        if (kind < 5) {   // the timer restarts this long after the change
            const uint32_t at[] = {500, 3000, 5500, 20000, 21000};
            run(3000);
            a.loseUp = true;
            setAll();
            run(at[kind]);
            a.timer = &t2;
            a.loseUp = false;
        } else if (kind == 5) {
            a.loseUp = true;
            run(3000);
            setAll();
            run(3000);
            a.loseUp = false;
        } else {
            run(3000);
            a.link.quiet(true);
            a.timer = &t2;
            run(3000);
            setAll();
            run(10000);
            a.link.quiet(false);
            a.timer = &t3;
        }
        run(40000);
        for (unsigned s = 0; s < gate::kSeats; ++s) {
            const gate::Slot& g = a.timer->state.slots[s];
            CHECK(g.on && g.mhz == 5700 + 20 * s && mine[s].on && mine[s].mhz == g.mhz);
        }
        CHECK(sync.undone() == 0);
    }
}

// The program's connection drops for a while in a heat: it gets every pass,
// once and in order, also more than the socket's queue holds.
static void testBridgeClientBack() {
    for (unsigned missed : {1u, 2u, 30u}) {
        Timer t(70);
        Air a(&t);
        Bridge b(a.now);
        b.run(a, 1500);
        b.open(a.now);
        b.run(a, 500);
        t.station.addPass(7, t.state.nowMs, 900);
        b.run(a, 1000);
        b.close();
        for (unsigned i = 0; i < missed; ++i) {
            b.run(a, 1200);
            t.station.addPass((uint8_t)(i % 7), t.state.nowMs, 900);
        }
        b.run(a, 1000);
        b.open(a.now);
        b.run(a, 3000);
        t.station.addPass(6, t.state.nowMs + 1, 900);
        b.run(a, 1500);
        std::vector<Bridge::Got> got = b.passes();
        CHECK(got.size() == missed + 2 && b.drops == 0);
        for (unsigned i = 0; i < missed && i + 1 < got.size(); ++i) CHECK(got[i + 1].seat == i % 7 + 1);
        for (unsigned i = 1; i < got.size(); ++i) CHECK(got[i].us > got[i - 1].us);
        // Gone longer than the missed passes are kept for: the old ones are nobody's.
        b.close();
        t.station.addPass(1, t.state.nowMs, 900);
        b.run(a, bridge::kMissedMs + 2000);
        t.station.addPass(2, t.state.nowMs, 900);
        b.run(a, 3000);
        b.open(a.now);
        b.run(a, 3000);
        got = b.passes();
        CHECK(got.size() == missed + 3 && got.back().seat == 3 && b.feed.lost() == 1);
    }
    // A program that reads nothing for a while is not flooded.
    Timer t(70);
    Air a(&t);
    Bridge b(a.now);
    b.run(a, 1500);
    b.open(a.now);
    b.reads = false;
    for (unsigned i = 0; i < 20; ++i) t.station.addPass((uint8_t)(i % 8), t.state.nowMs + i * 200, 900);
    b.run(a, 2500);
    CHECK(b.connected);
    b.reads = true;
    b.run(a, 4000);
    CHECK(b.passes().size() == 16 && b.drops == 0);   // 4 are within the minimum lap of the seat's last
}

// The base station restarts with a program connected, perhaps twice: the
// program that comes back gets the passes made meanwhile, at its own clock's
// times, and none it had before.
static void testBridgePassesAfterRestart() {
    for (unsigned missed : {0u, 2u, 12u, 20u})
        for (int kind = 0; kind < 4; ++kind) {   // plain, two restarts, no pass before, the timer restarted too
            Timer first(70), second(71);
            Timer* t = &first;
            Air a(t);
            Bridge b(a.now);
            b.run(a, 1500);
            b.open(a.now);
            b.run(a, 300);
            if (kind != 2) t->station.addPass(7, t->state.nowMs, 900);
            b.run(a, 2000);
            CHECK(b.passes().size() == (kind == 2 ? 0u : 1u));
            if (kind == 3) t = &second;
            bridge::Mark mark = b.mark();
            Air air2(t);
            air2.now = a.now;
            Air* air = &air2;
            Bridge after(air->now);
            after.feed.resume(mark);
            after.run(*air, 2000);
            Air air3(t);
            Bridge again(air->now);
            Bridge* now = &after;
            if (kind == 1) {
                again.feed.resume(after.mark());
                air3.now = air->now;
                air = &air3;
                now = &again;
            }
            for (unsigned i = 0; i < missed; ++i) {
                t->station.addPass((uint8_t)(i % 7), t->state.nowMs, 900);
                now->run(*air, 1200);
            }
            uint32_t lastMs = t->state.nowMs - 1200;
            now->run(*air, 2000);
            now->open(air->now);
            now->run(*air, 300);
            CHECK(now->passes().empty());   // the program has not set the clock yet
            now->setClock(1798000000000ull);
            uint32_t setMs = t->state.nowMs;
            now->run(*air, 2000);
            std::vector<Bridge::Got> got = now->passes();
            CHECK(got.size() == missed && now->drops == 0);
            for (unsigned i = 0; i < got.size(); ++i) {
                CHECK(got[i].seat == i % 7 + 1);
                int64_t want = 1798000000000000ll - ((int64_t)(setMs - lastMs) + (int64_t)(missed - 1 - i) * 1200) * 1000;
                CHECK(llabs((int64_t)got[i].us * (got[i].us < 100000000000000ull ? 1000 : 1) - want) < 100000);
            }
        }
    // It starts again with 12 passes confirmed that the program has not had:
    // the program gets them first, and then the new one.
    for (bool sendsAll : {false, true}) {
        Timer t(73);
        t.sendsAll = sendsAll;
        Air a(&t);
        for (unsigned i = 0; i < 40; ++i) t.station.addPass((uint8_t)(i % 8), 30000 + i * 500, 900);
        a.run(3000);
        bridge::Mark mark{};
        mark.timer = a.link.net(), mark.boot = 73, mark.id = 28, mark.client = true;
        Air air2(&t);
        air2.now = a.now;
        Bridge b(air2.now);
        b.feed.resume(mark);
        b.open(air2.now);
        b.setClock(1798000000000ull);
        while (!air2.link.passCount()) b.run(air2, 1);
        t.station.addPass(7, t.state.nowMs, 900);
        b.run(air2, 8000);
        std::vector<Bridge::Got> got = b.passes();
        CHECK(got.size() == 13 && b.drops == 0);
        for (unsigned i = 0; i < got.size(); ++i) CHECK(got[i].seat == (i < 12 ? (28 + i) % 8 : 7) + 1);
    }
    // It starts again with another timer in use, which can have the same number
    // of its start: that one's passes are the program's from now on.
    for (uint16_t boot : {73, 74}) {
        Timer t(boot);
        Air a(&t);
        for (unsigned i = 0; i < 10; ++i) t.station.addPass(0, 30000 + i * 500, 900);
        a.run(3000);
        bridge::Mark mark{};
        mark.timer = 0x80112233, mark.boot = 73, mark.id = 28, mark.client = true;
        Bridge b(a.now);
        b.feed.resume(mark);
        b.open(a.now);
        b.setClock(1798000000000ull);
        b.run(a, 1000);
        for (unsigned i = 1; i < 5; ++i) t.station.addPass((uint8_t)i, t.state.nowMs, 900), b.run(a, 500);
        std::vector<Bridge::Got> got = b.passes();
        CHECK(got.size() == 4 && b.feed.lost() == 0 && b.feed.skipped() == 10);
        for (unsigned i = 0; i < got.size(); ++i) CHECK(got[i].seat == i + 2);
        CHECK(b.mark().timer == a.link.net() && b.mark().boot == boot && b.mark().id == 14);
    }
    // A program that never sets the clock gets them all the same.
    Timer t(72);
    Air a(&t);
    Bridge b(a.now);
    bridge::Mark mark{};
    mark.client = true;
    b.feed.resume(mark);
    b.run(a, 1500);
    t.station.addPass(1, t.state.nowMs, 900);
    b.run(a, 500);
    b.open(a.now);
    b.run(a, bridge::kClockWaitMs + 500);
    CHECK(b.passes().size() == 1);
}

// Passes are in the socket's queue and not yet with the program when it goes,
// or when the base station restarts: it gets them when it is back.
static void testBridgePassesInQueue() {
    for (uint32_t goneMs : {5000u, 40000u, 55000u}) {
        Timer t(74);
        Air a(&t);
        Bridge b(a.now);
        b.run(a, 1500);
        b.open(a.now);
        b.run(a, 500);
        b.reads = false;
        for (unsigned i = 0; i < 7; ++i) t.station.addPass((uint8_t)i, t.state.nowMs, 900), b.run(a, 200);
        b.close();
        b.reads = true;
        b.run(a, goneMs);
        b.open(a.now);
        b.run(a, 3000);
        std::vector<Bridge::Got> got = b.passes();
        CHECK(got.size() == 7);
        for (unsigned i = 0; i < got.size(); ++i) CHECK(got[i].seat == i + 1);
        CHECK(b.feed.lost() + b.port.box.stats().expired == 0);
    }
    for (unsigned read : {0u, 1u, 3u}) {   // how many of them the program got first
        Timer t(75);
        Air a(&t);
        Bridge b(a.now);
        b.run(a, 1500);
        b.open(a.now);
        b.run(a, 500);
        for (unsigned i = 0; i < 7; ++i) {
            b.reads = i < read;
            t.station.addPass((uint8_t)i, t.state.nowMs, 900), b.run(a, 200);
        }
        CHECK(b.passes().size() == read);
        Air air2(&t);
        air2.now = a.now;
        Bridge after(air2.now);
        after.feed.resume(b.mark());
        after.run(air2, 3000);
        after.open(air2.now);
        after.setClock(1798000000000ull);
        after.run(air2, 3000);
        std::vector<Bridge::Got> got = after.passes();
        CHECK(got.size() == 7 - read);
        for (unsigned i = 0; i < got.size(); ++i) CHECK(got[i].seat == read + i + 1);
    }
}

// The timer restarts while the program is away, with passes at the base
// station that the program has not had: it gets those too, at their times.
static void testBridgePassesOverTimerRestart() {
    Timer t(76), t2(77);
    Air a(&t);
    Bridge b(a.now);
    b.run(a, 1500);
    b.open(a.now);
    b.run(a, 500);
    t.station.addPass(0, t.state.nowMs, 900);
    b.run(a, 1000);
    b.close();
    for (unsigned i = 1; i < 4; ++i) t.station.addPass((uint8_t)i, t.state.nowMs, 900), b.run(a, 1500);
    a.timer = &t2;
    b.run(a, 5000);
    t2.station.addPass(4, t2.state.nowMs, 900);
    b.run(a, 1500);
    b.open(a.now);
    b.run(a, 3000);
    std::vector<Bridge::Got> got = b.passes();
    CHECK(got.size() == 5);
    const int want[] = {0, 1000, 2500, 4000, 10500};
    for (unsigned i = 0; i < got.size(); ++i) {
        CHECK(got[i].seat == i + 1);
        CHECK(llabs((int64_t)(got[i].us - got[0].us) - want[i] * 1000ll) < 60000);
    }
}

// The link is gone while the timer counts more passes than half its numbers:
// those it no longer has are counted as lost, and the new ones come.
static void testPassesAfterLongGap() {
    for (uint32_t made : {300u, 32000u, 40000u, 65000u}) {
        Timer t(78);
        Air a(&t);
        Bridge b(a.now);
        b.run(a, 1500);
        b.open(a.now);
        b.run(a, 500);
        t.station.addPass(0, t.state.nowMs, 900);
        b.run(a, 500);
        CHECK(a.link.passCount() == 1 && b.passes().size() == 1);
        a.loseDown = true;
        b.run(a, 5000);
        for (uint32_t i = 0; i < made; ++i) t.station.addPass((uint8_t)(i % 8), t.state.nowMs - 20 * (made - i) / 1000, 900);
        a.loseDown = false;
        b.run(a, 20000);
        CHECK(a.link.passCount() == 257 && a.link.lostPasses() == made - 256);
        t.station.addPass(5, t.state.nowMs, 900);
        b.run(a, 1000);
        CHECK(a.link.passCount() == 258 && a.link.pass(258)->seat == 5 && t.station.waiting() == 0);
        CHECK(b.passes().size() > 1 && b.passes().back().seat == 6 && b.feed.lost() == made - 256);
    }
    // The timer restarts twice while the program is away: the clock of its
    // first start is gone, so that pass has no time, and is counted.
    Timer t(79), t2(80), t3(81);
    Air a(&t);
    Bridge b(a.now);
    b.run(a, 1500);
    b.open(a.now);
    b.run(a, 500);
    b.close();
    for (Timer* one : {&t, &t2, &t3}) {
        a.timer = one;
        b.run(a, 4000);
        one->station.addPass(0, one->state.nowMs, 900);
        b.run(a, 1000);
    }
    b.open(a.now);
    b.run(a, 3000);
    CHECK(b.passes().size() == 2 && b.feed.lost() == 1);
}

// A round's state and its start are told together: never a staged round with
// the start of the one before, also with passes waiting at the press.
static void testStartToldWithState() {
    for (unsigned passes : {0u, 1u, 12u}) {
        Timer t(71);
        Air a(&t, air::kModulation);
        a.run(8000);
        a.api("POST", "/api/cmd", "cmd=start&delay=0");
        a.run(3000);
        a.api("POST", "/api/cmd", "cmd=stop");
        a.run(3000);
        a.api("POST", "/api/cmd", "cmd=start&delay=4000");
        for (unsigned i = 0; i < passes; ++i) t.station.addPass(0, t.state.nowMs, 900);
        bool seen = false, wrong = false;
        for (int i = 0; i < 800; ++i) {
            a.run(5);
            std::string s = a.api("GET", "/api/state", "");
            if (t.starts < 2 || s.find("\"race\":2,") == std::string::npos) continue;
            seen = true;
            char want[32];
            snprintf(want, sizeof want, "\"start\":%lu,", (unsigned long)t.state.raceStartMs);
            wrong |= s.find(want) == std::string::npos;
        }
        CHECK(seen && !wrong);
    }
}

// The timer keeps 256 of 300 passes, all of which a base station has had.
static void keepsPasses(Timer& t, uint32_t raceFromMs) {
    for (unsigned i = 0; i < 300; ++i) {
        t.station.addPass((uint8_t)(i % 8), i < 290 ? 1000 + i * 100 : raceFromMs + i, 900);
        gate::Poll had;
        had.boot = t.station.boot();
        had.ack = (uint16_t)(i + 1);
        t.station.accept(had);
    }
}
static bool inOrder(const base::Link& l, unsigned firstId) {
    for (uint32_t n = 1; n <= l.passCount(); ++n)
        if (!l.pass(n) || l.pass(n)->id != firstId + n - 1) return false;
    return true;
}

// As told, though packed.
static void testStoredPass() {
    const gate::Pass far{65535, 7, UINT32_MAX, 4092, 5917};
    const gate::Pass p = base::StoredPass(65535, far).pass();
    CHECK(base::StoredPass(65535, far).boot == 65535 && !base::StoredPass(65535, far).either);
    CHECK(p.id == 65535 && p.seat == 7 && p.ms == UINT32_MAX && p.peak == 4092 && p.mhz == 5917);
    // What no timer sends does not turn into a seat there is, or a weak pass.
    const gate::Pass odd = base::StoredPass(1, {1, 16, 1, 65535, 0}).pass();
    CHECK(odd.seat >= gate::kSeats && odd.peak > 4092);
}

// A base station that starts while the timer keeps many passes: a new one
// comes at once, the old ones behind it, and then all are there once, in order.
void testOlderPassesLast() {
    for (int race = 0; race < 3; ++race)
        for (unsigned loss : {0u, 20u}) {
            Timer t(72);
            t.state.nowMs = 1000 + 50000;
            keepsPasses(t, t.state.nowMs - 10000);
            if (race == 1) t.lapRF = 2, t.lapRFFromMs = t.state.nowMs - 10000;
            if (race == 2) t.state.race = gate::kRaceRunning, t.state.raceStartMs = t.state.nowMs - 10000;
            Air a(&t, air::kModulation);
            a.loss = loss;
            a.rnd = 7919;
            const uint32_t run = a.link.passRun();
            while (!a.link.boot()) a.run(1);
            unsigned made = 300;
            uint32_t first = 0, slowest = 0;   // the first also waits for the seats and the race
            // New ones all the while: each waits for no old one.
            while (a.link.passRun() == run && a.now < 90000) {
                t.station.addPass(3, t.state.nowMs, 900);
                ++made;
                const uint32_t at = a.now;
                while (a.now - at < 60000 && (!a.link.passCount() || a.link.pass(a.link.passCount())->id != made)) a.run(1);
                if (!first) first = a.now - at;
                else if (a.now - at > slowest) slowest = a.now - at;
                a.run(1500);
            }
            printf("restart, %u%% lost: the first new pass after %lu ms, others after at most %lu, all after %lu\n", loss,
                   (unsigned long)first, (unsigned long)slowest, (unsigned long)a.now - 1000);
            CHECK(first < (loss ? 8000u : 4000u) && slowest < (loss ? 8000u : 1000u) && a.now < (loss ? 90000u : 30000u));
            const uint32_t after = a.link.passRun();
            a.run(2 * base::kOlderAfterMs);
            CHECK(a.link.passRun() == after && after != run && !a.link.olderComing() && a.link.lostPasses() == 0);   // once
            const uint32_t n = a.link.passCount();
            CHECK(a.link.pass(n)->id == made && !a.link.pass(n - base::kPasses));
            for (uint32_t k = 0; k < base::kPasses; ++k)
                CHECK(a.link.pass(n - k) && a.link.pass(n - k)->id == made - k);
            char want[64];
            snprintf(want, sizeof want, "\"id\":%u,\"seat\":3", made);
            char since[32];
            snprintf(since, sizeof since, "since=%lu", (unsigned long)n - 1);
            CHECK(has(a.api("GET", "/api/state", since), want));
        }
    // Few are kept: all, from the first. None: nothing is asked for.
    for (unsigned kept : {0u, 1u, 5u, 6u, 10u, 11u}) {
        Timer t(73);
        for (unsigned i = 0; i < kept; ++i) t.station.addPass(0, 1000 + i, 900);
        gate::Poll had;
        had.boot = 73;
        had.ack = (uint16_t)kept;
        t.station.accept(had);
        Air a(&t);
        a.run(6000);
        CHECK(a.link.passCount() == kept && inOrder(a.link, 1) && !a.link.olderComing() && !a.link.pendingCommands());
        t.station.addPass(0, t.state.nowMs, 900);
        a.run(3000);
        CHECK(a.link.passCount() == kept + 1 && inOrder(a.link, 1) && a.link.lostPasses() == 0);
    }
    // Answers that come late, after the next question, are not taken twice.
    {
        Timer t(76);
        t.state.nowMs = 60000;
        keepsPasses(t, 50000);
        Air b(&t);
        Air::Packet late;
        unsigned twice = 0;
        while (b.now < 40000) {
            b.run(1);
            lorapkt::Packet p;
            if (b.reply.on && lorapkt::decode(b.reply.data, b.reply.n, p) && p.type == lorapkt::kTypeGateOlder) late = b.reply;
            else if (late.n && b.link.awaiting()) b.link.received(late.data, late.n, -70, 9.5f, b.now), late.n = 0, ++twice;
        }
        CHECK(twice > 20 && !b.link.olderComing() && b.link.passCount() == base::kPasses && inOrder(b.link, 45));
    }
    // More of them than there is room for: the newest stay.
    {
        Timer now(77), before(77);
        now.state.nowMs = before.state.nowMs = 60000;
        keepsPasses(now, 50000);
        keepsPasses(before, 50000);
        Air b(&now);
        while (!b.link.boot()) b.run(1);
        for (unsigned i = 0; i < 100; ++i) now.station.addPass(2, 60000 + i, 900);
        while (!b.link.passCount() || b.link.pass(b.link.passCount())->id != 400) b.run(1);
        b.timer = &before;   // it answers for ids 45 to 300, as one that has sent the newest of them
        gate::Poll start;
        start.net = gate::kDefaultNet, start.ack = gate::kNewestFirst;
        before.station.accept(start);
        start.boot = 77, start.ack = 300;
        before.station.accept(start);
        b.run(20000);
        const uint32_t n = b.link.passCount();
        CHECK(!b.link.olderComing() && n >= base::kPasses && b.link.pass(n)->id == 400);
        for (uint32_t k = 0; k < base::kPasses; ++k) CHECK(b.link.pass(n - k) && b.link.pass(n - k)->id == 400 - k);
    }
    // The timer starts again meanwhile: what was read stays, the new one's go after it.
    Timer first(74), second(75);
    first.state.nowMs = 60000;
    keepsPasses(first, 50000);
    Air a(&first);
    while (!a.link.olderComing()) a.run(1);
    a.run(1000);
    CHECK(a.link.olderComing() && a.link.passCount() == 5);
    const uint32_t run = a.link.passRun();
    a.timer = &second;
    second.station.addPass(1, 5, 900);
    a.run(3000);
    const uint32_t n = a.link.passCount();
    CHECK(a.link.passRun() != run && n > 11 && !a.link.olderComing() && a.link.lostPasses() == 0);
    CHECK(a.link.pass(n)->boot == 75 && a.link.pass(n)->id == 1);
    for (uint32_t k = 1; k < n; ++k) CHECK(a.link.pass(k)->boot == 74 && a.link.pass(k)->id == 301 - n + k);
}

static void asksNewestFirst(Timer& t) {   // as a base station that has just started
    gate::Poll p;
    p.net = gate::kDefaultNet, p.ack = gate::kNewestFirst;
    t.station.accept(p);
}

// What waits for the older passes while they are read, and what does not.
static void testWhileOlderAreRead() {
    // A round that the timer starts itself is known as soon as ever.
    for (uint32_t after : {1500u, 4000u, 9000u}) {
        Timer t(72);
        t.state.nowMs = 60000;
        keepsPasses(t, 50000);
        Air a(&t, air::kModulation);
        while (!a.link.olderComing()) a.run(1);
        a.run(after);
        CHECK(a.link.olderComing());
        CHECK(has(a.api("GET", "/api/state", ""), "\"older_coming\":true"));
        t.session.start(t.state.nowMs, 0);
        const uint32_t start = t.state.nowMs, at = a.now;
        auto known = [&] {
            for (unsigned i = 0; i < a.link.roundCount(); ++i)
                if (a.link.round(i).startMs == start) return true;
            return false;
        };
        while (!known() && a.now - at < 60000) a.run(1);
        CHECK(a.now - at < 3000 && a.link.olderComing());
        a.run(40000);
        CHECK(has(a.api("GET", "/api/state", ""), "\"older_coming\":false") && a.link.passCount() == base::kPasses);
    }
    // A program that comes back waits for those it missed and no longer, a
    // first one for none. Each comes once and in order, also when the rest
    // have got their numbers.
    for (unsigned loss : {0u, 20u})
        for (int missed : {-1, 0, 7, 12, 40}) {   // -1: the first program
            Timer t(73);
            t.state.nowMs = 451000;
            for (unsigned i = 1; i <= 300; ++i) {
                t.station.addPass((uint8_t)(i % 8), 100000 + i * 1000, 900);
                gate::Poll had;
                had.boot = 73, had.ack = (uint16_t)i;
                t.station.accept(had);
            }
            t.lapRF = 2, t.lapRFFromMs = 380000;
            Air a(&t, air::kModulation);
            a.now = 400500;   // 50 s after the last pass, on the timer's clock 50 s ahead
            a.loss = loss, a.rnd = 7919;
            bridge::PassFeed feed;
            bridge::Mark mark{};
            if (missed >= 0) mark.boot = 73, mark.id = (uint16_t)(300 - missed), mark.client = true;
            feed.resume(mark);
            feed.connected(a.now);
            std::vector<uint32_t> made, got;   // when; and which one, by its peak
            uint32_t slowest = 0;
            const uint32_t from = a.now;
            bool read = false;
            while (a.now - from < 100000) {
                if ((a.now - from) % 1000 == 500 && a.now - from > 3000 && a.now - from < 80000)
                    t.station.addPass((uint8_t)(made.size() % 8), t.state.nowMs, (uint16_t)(1000 + made.size())), made.push_back(a.now);
                a.run(1);
                read |= a.link.olderComing();
                feed.feed(a.link, a.now, true, [&](uint8_t, uint32_t, uint16_t peak) {
                    got.push_back(peak);
                    if (peak >= 1000 && a.now - made[peak - 1000] > slowest) slowest = a.now - made[peak - 1000];
                    return true;
                });
            }
            CHECK(read && !a.link.olderComing());
            // Of those before it, the ones made less than a minute ago: 10.
            const size_t old = missed < 0 ? 0 : missed < 10 ? missed : 10;
            CHECK(got.size() == old + made.size());
            for (size_t i = 0; i < got.size(); ++i) CHECK(got[i] == (i < old ? 900 : 1000 + i - old));
            printf("a program %s that missed %d, %u%% lost: the longest wait for a new pass %lu ms\n", missed < 0 ? "for the first time" : "back", missed < 0 ? 0 : missed, loss, (unsigned long)slowest);
            CHECK(slowest < (loss ? 12000u : 2500u));
        }
    // Commands from the page go first, also those that come while others wait.
    {
        Timer t(72);
        t.state.nowMs = 60000;
        keepsPasses(t, 50000);
        Air a(&t, air::kModulation);   // the reading takes a while
        while (!a.link.olderComing()) a.run(1);
        a.run(500);
        auto change = [&](uint8_t seat) {
            const uint8_t args[7] = {seat, 1, 0x1A, 0x17, 0x84, 0x03, 255};
            CHECK(a.link.command(gate::kCmdSetSlot, args, sizeof args, a.now));
        };
        for (uint8_t i = 0; i < 3; ++i) change(i);
        for (uint32_t end = a.now + 5000; t.slotSets < 1 && a.now < end;) a.run(1);
        change(3);
        unsigned before = 0;   // questions that went ahead of it
        for (uint32_t end = a.now + 5000; t.slotSets < 4 && a.now < end;) {
            const bool on = a.poll.on;
            a.run(1);
            lorapkt::Packet p;
            gate::Poll q;
            if (!on && a.poll.on && lorapkt::decode(a.poll.data, a.poll.n, p) && gate::decodePoll(p, q)) before += q.cmd == gate::kCmdGetOlder;
        }
        CHECK(t.slotSets == 4 && !before && a.link.olderComing());
        // The timer's update has the air: none are asked for meanwhile.
        for (uint32_t end = a.now + 20000; a.link.olderRead() < 10 && a.now < end;) a.run(1);
        a.link.quiet(true);
        a.run(2000);
        const unsigned held = a.link.olderRead();
        a.run(5000);
        CHECK(a.link.olderComing() && held >= 10 && a.link.olderRead() == held && !a.link.pendingCommands());
        a.link.quiet(false);
        a.run(40000);
        CHECK(!a.link.olderComing() && a.link.passCount() == base::kPasses && inOrder(a.link, 45));
    }
    // It takes longer than it would for an older timer: read once all the same.
    {
        Timer t(72);
        t.state.nowMs = 60000;
        keepsPasses(t, 50000);
        Air a(&t, air::kModulation);
        a.loss = 45, a.rnd = 7919;
        while (!a.link.olderComing()) a.run(1);
        const uint32_t run = a.link.passRun(), from = a.now;
        while (a.link.passRun() == run && a.now - from < 600000) a.run(1);
        CHECK(a.now - from > base::kOlderAfterMs && !a.link.olderComing() && a.link.passCount() == base::kPasses && inOrder(a.link, 45));
    }
    // Another timer is chosen meanwhile: nothing of what was half read is left.
    // Or this one starts again, and another base station has asked it since:
    // its older ones come when nobody flies.
    for (bool restarts : {false, true}) {
        Timer first(74), second(75);
        first.state.nowMs = 60000;
        keepsPasses(first, 50000);
        keepsPasses(second, 50000);
        Air a(&first);
        while (!a.link.olderComing()) a.run(1);
        a.run(1500);
        CHECK(a.link.olderComing() && a.link.olderRead() > 9);
        const uint32_t half = a.link.passCount() + a.link.olderRead();
        if (restarts) asksNewestFirst(second);
        else a.link.unpair();
        a.poll.on = a.reply.on = false;
        a.timer = &second;
        a.run(20000);
        CHECK(!a.link.olderComing());
        if (restarts) {
            CHECK(a.link.passCount() == half + 5 && a.link.lostPasses() == 295 && a.link.pass(1)->boot == 74);
            a.run(base::kOlderAfterMs + 20000);
        }
        CHECK(!a.link.olderComing() && a.link.passCount() == base::kPasses && inOrder(a.link, 45));
        for (uint32_t k = 1; k <= base::kPasses; ++k) CHECK(a.link.pass(k)->boot == 75);
    }
    // Another base station has them all sent again meanwhile, so that the timer
    // says it keeps none: those already read are shown.
    {
        Timer t(72);
        t.state.nowMs = 60000;
        keepsPasses(t, 50000);
        Air a(&t);
        while (a.link.olderRead() < 10) a.run(1);
        gate::Poll all;
        all.net = gate::kDefaultNet;
        t.station.accept(all);
        a.run(20000);
        const uint32_t n = a.link.passCount();
        CHECK(!a.link.olderComing() && !a.link.olderRead() && n >= 15 && inOrder(a.link, 301 - n));
    }
    // Ids go round after 65,535: 0 is one too, and those over 32,767.
    for (uint32_t made : {40000u, 65534u, 65540u, 65541u, 65600u}) {
        Timer t(76);
        t.state.nowMs = 450000;
        for (uint32_t i = 1; i <= made; ++i) {
            t.station.addPass(1, 300000 + i, 900);
            gate::Poll had;
            had.boot = 76, had.ack = (uint16_t)i;
            t.station.accept(had);
        }
        Air a(&t);
        a.run(20000);
        CHECK(!a.link.olderComing() && a.link.passCount() == base::kPasses && a.link.lostPasses() == 0);
        t.station.addPass(1, t.state.nowMs, 900);
        a.run(2000);
        CHECK(a.link.passCount() == base::kPasses + 1);
        for (uint32_t k = 0; k < base::kPasses; ++k) CHECK(a.link.pass(base::kPasses + 1 - k) && a.link.pass(base::kPasses + 1 - k)->id == (uint16_t)(made + 1 - k));
    }
}

// The same with a timer that sends the oldest first: a new pass comes at once
// with the race's; the old ones follow when the race is over.
static void testRestartInRace() {
    for (bool lapRF : {false, true})
        for (unsigned loss : {0u, 20u}) {
            Timer t(72);
            t.sendsAll = true;
            t.state.nowMs = 1000 + 50000;
            uint32_t from = t.state.nowMs - 10000;
            keepsPasses(t, from);
            if (lapRF) t.lapRF = 2, t.lapRFFromMs = from;
            else t.state.race = gate::kRaceRunning, t.state.raceStartMs = from;
            Air a(&t, air::kModulation);
            a.loss = loss;
            a.rnd = 7919;
            while (!a.link.boot()) a.run(1);
            t.station.addPass(3, t.state.nowMs, 900);
            uint32_t made = a.now;
            while (a.now - made < 60000 && (!a.link.passCount() || a.link.pass(a.link.passCount())->id != 301)) a.run(1);
            CHECK(a.now - made < (loss ? 8000u : 4000u));
            CHECK(a.link.passCount() == 12 && a.link.pass(1)->id == 290 && a.link.lostPasses() == 0);   // the last before it too
            if (lapRF) a.link.setLapRF(true, 2);
            uint32_t run = a.link.passRun();
            a.run(base::kOlderAfterMs + 20000);
            CHECK(a.link.passCount() == 12 && a.link.passRun() == run);   // still racing
            t.lapRF = 0;
            t.state.race = gate::kRaceStopped;
            a.link.setLapRF(false, 0);
            a.run(60000);
            CHECK(a.link.passRun() != run && a.link.passCount() == gate::Station::kKept && a.link.lostPasses() == 0);
            CHECK(inOrder(a.link, 46));
            run = a.link.passRun();
            a.run(2 * base::kOlderAfterMs);
            CHECK(a.link.passRun() == run);   // once
        }
}

// Command numbers wrap: the one the timer names in its last refusal is left
// out, so a refusal is never taken for another command's.
static void testRefusedNumberSkipped() {
    Timer t(66);
    Air a(&t);
    a.run(1500);
    t.knowsRestart = false;
    unsigned told = 0;
    for (unsigned gap : {0u, 125u, 126u, 127u, 128u, 129u}) {   // stops between two refusals, a read of the race after each: 255 numbers
        for (unsigned i = 0; i < gap; ++i) a.api("POST", "/api/cmd", "cmd=stop"), a.run(200);
        CHECK(has(a.api("GET", "/api/state", ""), told ? "refused the restart" : "\"error\":null"));
        uint32_t before = a.link.failedCommands();
        a.api("POST", "/api/cmd", "cmd=restart");
        a.run(500);
        CHECK(a.link.failedCommands() == before + 1);
        ++told;
    }
    // One too old to say so is not asked.
    Timer old(67);
    old.older = true;
    a.timer = &old;
    a.run(3000);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=restart"), "older firmware"));
}

// A base station that starts during a round: until the race is read a page is
// told to wait, never that there is none; then the round is there.
static void testReadingAfterRestart() {
    Timer t(72);
    fillSession(t, 32);
    for (int i = 0; i < 200; ++i) {
        t.station.addPass(0, 1000 + i, 900);
        gate::Poll had;   // by the base station before it restarted
        had.boot = 72;
        had.ack = (uint16_t)(i + 1);
        t.station.accept(had);
    }
    t.session.start(50000, 0);
    t.session.step(51000, 0, false);
    Air a(&t, air::kModulation);
    uint32_t heard = 0, ready = 0;
    bool wrong = false;
    for (int i = 0; i < 4000 && !ready; ++i) {
        a.run(5);
        int status;
        std::string s = a.api("GET", "/api/state", "", &status);
        if (!a.link.boot()) {
            CHECK(status == 200 && s.find("\"timer\":null") != std::string::npos);
            continue;
        }
        if (!heard) heard = a.now;
        if (status == 503) continue;
        ready = a.now;
        wrong = !has(s, "\"state\":\"running\"") || !has(s, "\"race_mode\":true");
    }
    CHECK(ready && !wrong && ready - heard < 10000);
    // The link goes while it is being read: a page is not kept waiting.
    Air b(&t, air::kModulation);
    while (!b.link.boot()) b.run(1);
    b.loseUp = true;
    b.run(base::kReadingMs);
    CHECK(has(b.api("GET", "/api/state", ""), "\"race\":null") && has(b.api("GET", "/api/state", ""), "\"race_mode\":null"));
}

// Each settings command that is lost is told, until one of its own kind goes
// through; a seat change does not hide another seat's.
static void testEveryLostCommand() {
    Timer t(73);
    Air a(&t);
    a.run(1500);
    a.loseUp = true;
    CHECK(has(a.api("POST", "/api/cmd", "cmd=slot&seat=2&on=1&mhz=5800&t=900"), "\"ok\":true"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=saving&rest=0&rest_min=20&looks_per_s=4&eth_off=0&gps_sleep=0"), "\"ok\":true"));
    a.run(base::kCmdPatienceMs + 1000);
    a.loseUp = false;
    a.run(2500);   // the seat's was sent, so it is told last, once an answer shows that it was not carried out
    CHECK(has(a.api("GET", "/api/state", ""), "\"failed\":2,\"late\":0,\"waiting\":null,\"error\":\"the timer did not confirm the change of seat 3\""));
    a.api("POST", "/api/cmd", "cmd=saving&rest=0&rest_min=20&looks_per_s=4&eth_off=0&gps_sleep=0");
    a.api("POST", "/api/cmd", "cmd=slot&seat=4&on=1&mhz=5820&t=900");
    a.run(2500);
    CHECK(has(a.api("GET", "/api/state", ""), "\"error\":\"the timer did not confirm the change of seat 3\""));
    a.api("POST", "/api/cmd", "cmd=slot&seat=2&on=1&mhz=5800&t=900");
    a.run(2500);
    CHECK(has(a.api("GET", "/api/state", ""), "\"error\":null"));
}

int main() {
    testDetect();
    testFind();
    testHeard();
    testPassBeforeDetect();
    testDetectChangesWhileRead();
    testDetectOlderTimer();
    testConnectAndSlots();
    testSlotsReadAgain();
    testStaysDue();
    testPassesArriveOnceInOrder();
    testCommandsOnceWithLoss();
    testCommandExpires();
    testDoneAfterAll();
    testStartBy();
    testStopOfRound();
    testTimerRestart();
    testApiRefusals();
    testManyPasses();
    testSeatsAndClock();
    testUtcMovesNoPass();
    testSeatChangedAtTimer();
    testLossEachWay();
    testTimerBad();
    testNoise();
    testDefaultModulation();
    testStartBurst();
    testBlackout();
    testAway();
    testStartBeforeSeatReads();
    testPower();
    testClockReadBefore();
    testIdlePace();
    testRaceSession();
    testPageTime();
    testLapRFRace();
    testOlderTimer();
    testRaceRebuild();
    testAutoStartHold();
    testStopThenClear();
    testLostCommand();
    testRaceAtomicSnapshot();
    testBridgePasses();
    testBridgeRace();
    testFullSession();
    testPassBeforeSession();
    testCalledOffWhenFull();
    testRefused();
    testBaseRestart();
    testRestartCommand();
    testBridgeSeats();
    testBridgeSeatsOutage();
    testBridgePassesAfterRestart();
    testBridgeClientBack();
    testBridgePassesInQueue();
    testBridgePassesOverTimerRestart();
    testPassesAfterLongGap();
    testBridgeSeatsNotLost();
    testStoredPass();
    testOlderPassesLast();
    testWhileOlderAreRead();
    testRestartInRace();
    testRefusedNumberSkipped();
    testStartToldWithState();
    testReadingAfterRestart();
    testEveryLostCommand();
    printf("test_base_link: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
