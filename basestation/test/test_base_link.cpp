// The base station's link logic (common/base_link.cpp) against the timer's
// real end of the link (firmware/src/gate_link.cpp), over a simulated air
// that can lose packets.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string.h>

#include <string>

#include "base_link.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// The timer as lora.cpp runs it: commands carried out, a reply per poll. A
// seat change reaches the seats a while later, when the scan applies it.
struct Timer {
    static constexpr uint32_t kApplyMs = 150;
    gate::Station station;
    gate::State state;
    int starts = 0, stops = 0, slotSets = 0;
    uint16_t lastDelay = 0;
    gate::SetSlot lastSlot = {};
    uint32_t applyAtMs = 0;
    uint8_t heard = 0;   // polls for it, as lora.cpp counts them
    air::Budget budget;  // its time on the air, as lora.cpp keeps it
    explicit Timer(uint16_t boot) : station(gate::kDefaultNet, boot) {
        for (unsigned i = 0; i < gate::kSeats; ++i) state.slots[i] = {i == 0, (uint16_t)(5658 + 37 * i), 1000};
        state.seatsOn = 1;
        state.slotsCurrent = true;
    }
    void tick() {
        if (state.slotsCurrent || state.nowMs < applyAtMs) return;
        state.slots[lastSlot.seat] = {lastSlot.on, lastSlot.mhz, lastSlot.threshold};
        state.slotsCurrent = true;
    }
    size_t answer(const uint8_t* data, size_t n, uint8_t* out) {
        lorapkt::Packet pkt;
        gate::Poll q;
        if (!lorapkt::decode(data, n, pkt) || !gate::decodePoll(pkt, q) || q.net != station.net()) return 0;
        state.pollsHeard = ++heard;
        station.polled(state.nowMs);
        state.pollSnrQ = 6;   // 1.5 dB
        bool fresh = station.accept(q);
        if (fresh) {
            uint16_t d;
            gate::SetSlot s;
            if (gate::raceStartDelay(q, &d)) ++starts, lastDelay = d, state.race = gate::kRaceRunning,
                                             state.raceStartMs = state.nowMs + d;
            if (q.cmd == gate::kCmdRaceStop) ++stops, state.race = gate::kRaceStopped;
            if (gate::setSlotArgs(q, s)) {
                ++slotSets;
                lastSlot = s;
                state.slotsCurrent = false;
                applyAtMs = state.nowMs + kApplyMs;
            }
        }
        if (fresh && (q.cmd != gate::kCmdGetSlots || state.slotsCurrent)) station.done(q);
        state.pollRssi = -80;
        return station.reply(q, state, 1, out, sx::kMaxPayload);
    }
};

constexpr air::Modulation kFast = {7, 812500};

struct Air {
    base::Link link;
    Timer* timer;
    uint32_t now = 1000;
    bool loseUp = false, loseDown = false;
    unsigned loseUpEvery = 0, loseDownEvery = 0, polls = 0, replies = 0;   // every Nth poll or reply lost
    uint64_t baseAirUs = 0, timerAirUs = 0;   // each end's time on the air
    unsigned pushed = 0;
    // The protocol tests run at the fastest modulation, so their times stay
    // short; testDefaultModulation runs the one the link uses.
    explicit Air(Timer* t, air::Modulation m = kFast) : timer(t) { link.setModulation(m); }
    // Runs the link for ms milliseconds, a step per millisecond.
    void run(uint32_t ms) {
        for (uint32_t end = now + ms; now < end; ++now) {
            timer->state.nowMs = now + 50000;   // the timer's clock runs on its own
            timer->tick();
            uint8_t poll[sx::kMaxPayload], reply[sx::kMaxPayload];
            push();
            size_t n = link.poll(now, poll, sizeof poll);
            if (!n) continue;
            link.sendDone(true);
            baseAirUs += air::airtimeUs(link.modulation(), n);
            if (loseUp || (loseUpEvery && ++polls % loseUpEvery == 0)) continue;
            size_t m = timer->answer(poll, n, reply);
            if (m) timerSent(m);
            if (!m || lostDown()) continue;
            link.received(reply, m, -70, 9.5f, now);
        }
    }
    bool lostDown() { return loseDown || (loseDownEvery && ++replies % loseDownEvery == 0); }
    void timerSent(size_t m) {
        uint32_t a = air::airtimeUs(link.modulation(), m);
        timerAirUs += a;
        timer->budget.spend(timer->state.nowMs, a);
    }
    // The timer's pushes, as lora.cpp decides them.
    void push() {
        size_t bytes = timer->station.pushBytes();
        if (!bytes) return;
        uint32_t a = air::airtimeUs(link.modulation(), bytes), t = timer->state.nowMs;
        if (!timer->budget.afford(t, a) || !timer->station.pushFits(t, a / 1000 + 1)) return;
        uint8_t out[sx::kMaxPayload];
        size_t m = timer->station.push(timer->state.race, 1, out, sizeof out);
        timerSent(m);
        ++pushed;
        if (!lostDown()) link.received(out, m, -70, 9.5f, now);
    }
    std::string api(const char* method, const char* path, const char* form, int* status = nullptr) {
        char out[8192];
        size_t len;
        int s = link.api(method, path, form, now, out, sizeof out, &len);
        if (status) *status = s;
        return std::string(out, len);
    }
};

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
    CHECK(has(s, "\"slots\":null") && a.link.failedCommands() > 0);
    a.run(5000);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"slots\":[{\"on\":true,\"mhz\":5658,\"t\":1000}") && has(s, "\"error\":null"));
}

static void testPassesArriveOnceInOrder() {
    Timer t(7);
    Air a(&t);
    a.run(500);
    for (int i = 0; i < 5; ++i) t.station.addPass((uint8_t)i, 60000 + 1000 * i, 900);
    a.run(400);
    CHECK(a.link.passCount() == 5);
    CHECK(a.link.pass(1)->pass.seat == 0 && a.link.pass(5)->pass.ms == 64000 && a.link.pass(5)->boot == 7);
    // Replies lost: the passes come when the link is back, once each.
    a.loseDown = true;
    t.station.addPass(2, 70000, 800);
    t.station.addPass(3, 71000, 800);
    a.run(1000);
    CHECK(a.link.passCount() == 5 && !a.link.linkUp(a.now + 2000));
    a.loseDown = false;
    a.run(500);
    CHECK(a.link.passCount() == 7 && a.link.pass(7)->pass.id == 7 && t.station.waiting() == 0);
    std::string s = a.api("GET", "/api/state", "since=5");
    CHECK(has(s, "\"passes\":[{\"n\":6,\"boot\":7,\"id\":6,\"seat\":2,\"ms\":70000,\"peak\":800},{\"n\":7,"));
    CHECK(has(s, "\"next\":7}"));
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
    a.run(400);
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
    a.loseUp = false;
    a.run(500);
    CHECK(t.starts == 0 && a.link.failedCommands() == 1 && a.link.pendingCommands() == 0);
    CHECK(has(a.api("GET", "/api/state", ""), "\"error\":\"the timer did not confirm a command\""));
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
    CHECK(a.link.toLocalMs(51000, &local) && local == 1000);   // the timer runs 50 s ahead here
    a.run(25000);   // replies as quick as ever: the offset stays within its creep
    CHECK(a.link.toLocalMs(51000, &local) && (local == 1000 || local == 1001));
    Timer later(4322);   // a new timer boot: no offset until its status
    a.timer = &later;
    a.run(1);
    a.run(1000);
    CHECK(a.link.boot() == 4322 && a.link.toLocalMs(51000, &local) && local == 1000);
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
    CHECK(has(s, "\"snr\":1.5}") && has(s, "\"sf\":7,\"bw_khz\":812,\"snr_floor\":-7.5,\"poll_ms\":200"));
}

// Pushes heard after one that was missed wait at the base station, and go
// in as soon as a reply brings the missed one.
static void testPushAfterMissed() {
    Timer t(9);
    Air a(&t);
    a.run(1000);
    uint8_t out[sx::kMaxPayload];
    for (int i = 0; i < 5; ++i) {
        t.station.addPass((uint8_t)i, 60000 + i, 0);
        size_t m = t.station.push(0, 1, out, sizeof out);
        if (i) a.link.received(out, m, -70, 9.5f, a.now);   // the first is lost
    }
    CHECK(a.link.passCount() == 0);
    while (!a.link.passCount() && a.now < 5000) a.run(1);
    CHECK(a.link.passCount() == 5 && a.link.pass(5)->pass.id == 5 && a.link.pass(4)->pass.seat == 3);
}

// A command goes at once even while the timer's share of the air is spent.
static void testCommandWhileBusy() {
    Timer t(9);
    Air a(&t, air::kModulation);
    a.run(3000);
    for (int i = 0; i < 30; ++i) t.station.addPass((uint8_t)(i % 8), 70000 + i, 0);
    a.run(4000);   // the passes take the timer's air
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=3000"), "\"ok\":true"));
    uint32_t start = a.now;
    while (!t.starts && a.now - start < 5000) a.run(1);
    CHECK(t.starts == 1 && a.now - start <= 500);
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

// A slower modulation polls further apart, so the timer's replies stay
// within their share of the time, and the link still works.
// The air time each end may use in ms of running: its share, and the bucket.
static uint64_t allowedUs(uint32_t ms) { return (uint64_t)ms * 1000 / air::kShare + air::kBudgetUs; }

static void testDefaultModulation() {
    Timer t(10);
    Air a(&t, air::kModulation);
    a.run(3000);
    uint32_t passAirMs = air::airtimeUs(air::kModulation, lorapkt::kHeader + 16) / 1000 + 1;
    // A pass reaches the base station as soon as it is on the air, not at
    // the next poll.
    for (int i = 0; i < 5; ++i) {
        uint32_t before = a.link.passCount();
        t.station.addPass((uint8_t)i, 100 + i, 0);
        uint32_t start = a.now;
        while (a.link.passCount() == before && a.now - start < 5000) a.run(1);
        CHECK(a.now - start <= passAirMs + 2 * gate::kPushGuardMs + 300);
        a.run(2000 + 300 * i);
    }
    CHECK(a.pushed >= 4);
    // A command goes at once: carried out within a poll and a reply.
    CHECK(has(a.api("POST", "/api/cmd", "cmd=start&delay=3000"), "\"ok\":true"));
    uint32_t start = a.now;
    while (!t.starts && a.now - start < 5000) a.run(1);
    CHECK(t.starts == 1 && a.now - start <= 20);   // the simulated air delivers at once
    // Racing: a pass every 1.5 s for a minute, every tenth packet lost. Each
    // end stays within its share of the air, and every pass arrives.
    a.loseDownEvery = 10;
    uint64_t base0 = a.baseAirUs, timer0 = a.timerAirUs;
    for (int i = 0; i < 40; ++i) {
        t.station.addPass((uint8_t)(i % 8), 20000 + i, 0);
        a.run(1500);
    }
    a.loseDownEvery = 0;
    a.run(10000);
    CHECK(a.timerAirUs - timer0 <= allowedUs(70000) && a.baseAirUs - base0 <= allowedUs(70000));
    CHECK(a.link.linkUp(a.now) && a.link.passCount() == 45 && t.station.waiting() == 0);
    // Idle, polls go every kIdleShare idle polls' airtime.
    long polls0 = number(a.api("GET", "/api/state", ""), "\"polls\":");
    a.run(30000);
    long polls = number(a.api("GET", "/api/state", ""), "\"polls\":") - polls0;
    CHECK(polls >= (long)(30000 / a.link.pollEveryMs()) - 2 && polls <= (long)(30000 / a.link.pollEveryMs()) + 1);
}

int main() {
    testConnectAndSlots();
    testSlotsReadAgain();
    testPassesArriveOnceInOrder();
    testCommandsOnceWithLoss();
    testCommandExpires();
    testTimerRestart();
    testApiRefusals();
    testManyPasses();
    testSeatsAndClock();
    testSeatChangedAtTimer();
    testLossEachWay();
    testNoise();
    testPushAfterMissed();
    testCommandWhileBusy();
    testDefaultModulation();
    printf("test_base_link: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
