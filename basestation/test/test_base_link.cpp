// The base station's link logic (common/base_link.cpp) against the timer's
// real end of the link (firmware/src/gate_link.cpp), over a simulated air:
// packets take their time on it, a radio that sends hears nothing, and
// packets can be lost.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string.h>

#include <string>
#include <vector>

#include "base_link.h"
#include "laprf_bridge.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// The timer as lora.cpp runs it: commands carried out, a reply per poll. A
// seat change reaches the seats a while later, when the scan applies it.
struct Timer {
    static constexpr uint32_t kApplyMs = 150;
    gate::Station station;
    gate::State state;
    int starts = 0, stops = 0, slotSets = 0, powerSets = 0, turnOffs = 0, savingSets = 0;
    hw::SavingSettings saving;
    uint16_t lastDelay = 0;
    gate::SetSlot lastSlot = {};
    uint32_t applyAtMs = 0;
    uint8_t heard = 0;   // polls for it, as lora.cpp counts them
    racelogic::Session session;   // the timer's own race, as race.cpp runs it
    uint8_t lapRF = 0;            // the base station's LapRF client's race, as told
    bool older = false;           // answers as a timer from before the race session
    detect::Detector detector;    // the timer's own pass finder, as timing.cpp runs it
    int detectReads = 0;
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
        state.pollSnrQ = 6;   // 1.5 dB
        bool fresh = station.accept(q);
        if (fresh) {
            uint16_t d;
            gate::SetSlot s;
            if (gate::raceStartDelay(q, &d)) {
                ++starts, lastDelay = d, state.race = gate::kRaceRunning, state.raceStartMs = state.nowMs + d;
                uint8_t laps = gate::raceStartFinalLaps(q);
                if (!older) session.start(state.nowMs, d, laps != 0, laps);
            }
            racelogic::Format f;
            if (!older && gate::raceFormatArgs(q, f)) session.setFormat(f);
            if (!older && q.cmd == gate::kCmdRaceClear) session.clear();
            if (!older && q.cmd == gate::kCmdLapRFRace && q.argLen == 1) lapRF = q.args[0];
            if (q.cmd == gate::kCmdRaceStop) ++stops, state.race = gate::kRaceStopped, session.stop(state.nowMs);
            hw::PowerSettings ps;
            if (gate::powerArgs(q, ps)) ++powerSets, state.power.settings = ps;
            hw::SavingSettings v;
            if (gate::savingArgs(q, v)) ++savingSets, saving = v, state.saving = v;
            if (q.cmd == gate::kCmdPowerOff && state.power.source == hw::Source::Battery)
                ++turnOffs, state.power.turningOff = true;
            if (gate::setSlotArgs(q, s)) {
                ++slotSets;
                lastSlot = s;
                state.slotsCurrent = false;
                applyAtMs = state.nowMs + kApplyMs;
            }
        }
        if (fresh && (q.cmd != gate::kCmdGetSlots || state.slotsCurrent)) station.done(q);
        detect::Change change;
        if (fresh && gate::detectChange(q, change)) detector.apply(change, (uint64_t)state.nowMs * 1000);
        if (fresh && q.cmd == gate::kCmdGetDetect) ++detectReads;
        detector.tick((uint64_t)state.nowMs * 1000);
        detect::SeatView views[gate::kSeats];
        for (unsigned i = 0; i < gate::kSeats; ++i) views[i] = detector.view(i);
        state.detectCurrent = !older;
        state.detect = gate::packDetect(detector.linked(), detector.shared(), views);
        state.pollRssi = -80;
        session.step(state.nowMs, 0, lapRF != 0);
        static racelogic::Round rounds[racelogic::kRounds];
        for (unsigned i = 0; i < session.roundCount(); ++i) rounds[i] = session.round(i);
        state.session.state = session.state();
        state.session.format = session.format();
        state.session.nextMs = session.nextMs();
        state.session.count = session.roundCount();
        state.session.rounds = rounds;
        state.session.changes = session.changes();
        state.session.id = session.id();
        size_t m = station.reply(q, state, 1, out, sx::kMaxPayload);
        if (!older || !m) return m;
        // A timer from before: its status ends before the race part (7 bytes)
        // and the battery percent after it (1), and it has no race replies.
        lorapkt::Packet r;
        lorapkt::decode(out, m, r);
        if (r.type == lorapkt::kTypeGateRace) return 0;
        if (r.type == lorapkt::kTypeGateStatus) r.len = (uint8_t)(r.len - 9);
        return lorapkt::encode(r.type, r.seq, r.body, r.len, out, sx::kMaxPayload);
    }
};

constexpr air::Modulation kFast = {7, 812500};

struct Air {
    static constexpr uint32_t kTurnMs = 10;   // a poll's end to its reply's start: UARTs, the timer's work
    struct Packet {
        uint8_t data[sx::kMaxPayload];
        size_t n = 0;
        uint32_t start = 0, end = 0;
        bool on = false, lost = false;
    };
    base::Link link;
    Timer* timer;
    uint32_t now = 1000;
    bool loseUp = false, loseDown = false;
    unsigned loseUpEvery = 0, loseDownEvery = 0, polls = 0, replies = 0;   // every Nth poll or reply lost
    unsigned collisions = 0;
    Packet poll, reply;
    // The protocol tests run at the fastest modulation, so their times stay
    // short; the tests of the link's timing run the one it uses.
    explicit Air(Timer* t, air::Modulation m = kFast) : timer(t) { link.setModulation(m); }
    uint32_t airMs(size_t n) const { return air::airtimeUs(link.modulation(), n) / 1000 + 1; }
    // Runs the link for ms milliseconds, a step per millisecond.
    void run(uint32_t ms) {
        for (uint32_t end = now + ms; now < end; ++now) {
            timer->state.nowMs = now + 50000;   // the timer's clock runs on its own
            timer->tick();
            if (poll.on && now >= poll.end) {
                poll.on = false;
                link.sendDone(true, now);
                if (!poll.lost && !loseUp && !(loseUpEvery && ++polls % loseUpEvery == 0)) {
                    size_t m = timer->answer(poll.data, poll.n, reply.data);
                    if (m) {
                        reply.n = m;
                        reply.start = now + kTurnMs;
                        reply.end = reply.start + airMs(m);
                        reply.on = true;
                        reply.lost = false;
                    }
                }
            }
            if (reply.on && now >= reply.end) {
                reply.on = false;
                if (!reply.lost && !lostDown()) link.received(reply.data, reply.n, -70, 9.5f, now);
            }
            if (!poll.on) {
                size_t n = link.poll(now, poll.data, sizeof poll.data);
                if (n) {
                    poll.n = n;
                    poll.start = now;
                    poll.end = now + airMs(n);
                    poll.on = true;
                    // The timer is answering: neither hears the other.
                    poll.lost = reply.on;
                    if (reply.on) reply.lost = true, ++collisions;
                }
            }
        }
    }
    bool lostDown() { return loseDown || (loseDownEvery && ++replies % loseDownEvery == 0); }
    std::string api(const char* method, const char* path, const char* form, int* status = nullptr) {
        char out[16384];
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
    CHECK(has(a.api("GET", "/api/state", ""), "\"error\":\"the timer did not confirm the race start\""));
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
    // The timer runs 50 s ahead here; its status takes a turn and its
    // airtime to arrive.
    uint32_t flight = Air::kTurnMs + a.airMs(gate::kStatusBytes);
    CHECK(a.link.toLocalMs(51000, &local) && local >= 1000 && local <= 1000 + flight);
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
    CHECK(link.pendingCommands() == 5);
    CHECK(link.poll(now + 249, out, sizeof out) == 0 && link.pendingCommands() == 5 && link.failedCommands() == 0);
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
    CHECK(a.link.pass(120)->pass.id == 120 && a.link.pass(1)->pass.ms == 40000);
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
    CHECK(has(s, "\"utc\":1797811200"));

    // The format from the page, what is left out as the timer has it.
    int status;
    CHECK(has(a.api("POST", "/api/cmd", "cmd=format&laps=2&min_lap_ms=5000&auto=0&holeshot=0", &status),
              "\"ok\":true") && status == 200);
    CHECK(has(a.api("POST", "/api/cmd", "cmd=format&laps=99"), "out of range"));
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

    // No GPS time: null.
    t.state.utcMs = 0;
    t.session.stop(t.state.nowMs);
    a.run(1000);
    CHECK(has(a.api("GET", "/api/state", ""), "\"utc\":null"));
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
    auto take = [&]() { feed.feed(a.link, a.now, [&](uint8_t seat, uint32_t age, uint16_t) { got.push_back({seat, age}); }); };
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

    // The timer restarts: its passes from before are not reported, the new boot's are.
    t.station.addPass(4, t.state.nowMs, 900);   // at the base, not yet fed when the timer restarts
    a.run(300);
    uint32_t skipped = feed.skipped();
    Timer t2(42);
    a.timer = &t2;
    a.run(500);
    t2.station.addPass(5, t2.state.nowMs, 900);
    a.run(500);
    take();
    CHECK(got.size() == 5 && got[4].seat == 5 && feed.skipped() == skipped + 1);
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
    a.run(base::kCmdExpireMs + 1000);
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
    a.run(1500);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"detect\":{\"linked\":true,\"auto\":true,\"adapt\":true,\"sens\":640,\"drop\":160,\"seats\":[{\"own\":false"));
    CHECK(has(s, "\"enter\":1008") && has(s, "\"cal\":\"idle\""));   // the LapRF threshold of 1000, to 16 units
    CHECK(t.detectReads == 2);
    a.run(5000);
    CHECK(t.detectReads == 2);   // nothing changed
    CHECK(has(a.api("POST", "/api/cmd", "cmd=detect&sens=800&drop=320"), "\"ok\":true"));
    a.run(1500);
    CHECK(t.detector.shared().sens == 800 && t.detector.shared().drop == 320);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"sens\":800,\"drop\":320") && has(s, "\"error\":null"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=detect&seat=0&own=1&peak=2000"), "\"ok\":true"));
    a.run(1500);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"linked\":false") && has(s, "[{\"own\":true") && has(s, "\"peak\":2000"));
    CHECK(has(a.api("POST", "/api/cmd", "cmd=calibrate&seat=all&step=floor"), "\"ok\":true"));
    a.run(800);
    s = a.api("GET", "/api/state", "");
    CHECK(has(s, "\"cal\":\"floor\""));
    a.api("POST", "/api/cmd", "cmd=calibrate&seat=1&step=fly", &status);   // seat 2 is off
    CHECK(status == 400);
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

int main() {
    testDetect();
    testDetectOlderTimer();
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
    testDefaultModulation();
    testStartBurst();
    testBlackout();
    testStartBeforeSeatReads();
    testPower();
    testClockReadBefore();
    testIdlePace();
    testRaceSession();
    testLapRFRace();
    testOlderTimer();
    testRaceRebuild();
    testAutoStartHold();
    testStopThenClear();
    testLostCommand();
    testRaceAtomicSnapshot();
    testBridgePasses();
    testBridgeRace();
    printf("test_base_link: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
