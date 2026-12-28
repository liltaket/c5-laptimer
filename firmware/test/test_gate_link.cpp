// The gate link (src/gate_link.cpp): polls and replies through the LoRa
// header, pass delivery with acks and resends, command dedup, and what is
// refused.
#include <math.h>
#include <stdio.h>

#include <algorithm>
#include <string.h>

#include <string>

#include "gate_link.h"
#include "power_logic.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace gate;

// One poll from the base through the air to the timer.
static Poll overAir(const Poll& p) {
    uint8_t buf[sx::kMaxPayload];
    size_t n = encodePoll(p, 7, buf, sizeof buf);
    CHECK(n > 0);
    lorapkt::Packet pkt;
    CHECK(lorapkt::decode(buf, n, pkt));
    Poll got;
    CHECK(decodePoll(pkt, got));
    return got;
}

// The timer's reply to p, decoded as the base sees it.
static Reply answer(Station& st, const Poll& p, const State& s = State()) {
    uint8_t buf[sx::kMaxPayload];
    size_t n = st.reply(p, s, 9, buf, sizeof buf);
    CHECK(n > 0 && n <= sx::kMaxPayload);
    lorapkt::Packet pkt;
    CHECK(lorapkt::decode(buf, n, pkt));
    Reply r;
    CHECK(decodeReply(pkt, r));
    return r;
}

static Poll poll(uint16_t boot, uint16_t ack, uint8_t cmdSeq = 0, uint8_t cmd = kCmdNone) {
    Poll p;
    p.net = kDefaultNet;
    p.boot = boot;
    p.ack = ack;
    p.cmdSeq = cmdSeq;
    p.cmd = cmd;
    return p;
}

static void testRoundTrip() {
    Poll p = poll(0x1234, 0xBEEF, 5, kCmdSetSlot);
    const uint8_t args[] = {3, 1, 0x98, 0x16, 0xF4, 0x01, 255};   // seat 3, 5784 MHz, 500, gain unchanged
    memcpy(p.args, args, sizeof args);
    p.argLen = sizeof args;
    Poll q = overAir(p);
    CHECK(q.net == kDefaultNet && q.boot == 0x1234 && q.ack == 0xBEEF && q.cmdSeq == 5 && q.cmd == kCmdSetSlot);
    SetSlot s;
    CHECK(setSlotArgs(q, s));
    CHECK(s.seat == 3 && s.on && s.mhz == 5784 && s.threshold == 500 && s.gain == -1);

    Station st(kDefaultNet, 77);
    State state;
    state.nowMs = 123456789;
    state.raceStartMs = 120000000;
    state.race = kRaceRunning;
    state.seatsOn = 0x0B;
    state.pollRssi = -97;
    state.pollSnrQ = -10;   // -2.5 dB
    state.pollsHeard = 201;
    state.levels[0] = 1000;
    state.levels[7] = 4095;
    Reply r = answer(st, q, state);
    CHECK(r.type == lorapkt::kTypeGateStatus && r.net == kDefaultNet && r.boot == 77);
    CHECK(r.nowMs == 123456789 && r.raceStartMs == 120000000 && r.race == kRaceRunning);
    CHECK(r.seatsOn == 0x0B && r.pollRssi == -97 && r.waiting == 0);
    CHECK(r.haveLevels && r.levels[0] == 992 && r.levels[1] == 0 && r.levels[7] == 4080);   // to 16 units
    CHECK(r.seatsSum == 0);   // seats not known yet
    CHECK(r.havePollLink && r.pollSnrQ == -10 && r.pollsHeard == 201);
    // No charger reading: the power is unknown but its settings go along.
    CHECK(r.havePower && !r.power.batMv.known && r.power.source == hw::Source::Unknown);
    CHECK(r.power.charge == hw::Charge::Unknown && !r.power.chargeMa.known && !r.power.faults.known);
    CHECK(r.power.settings.charge && r.power.settings.maxMa == 1024 && r.power.settings.fullMv == 4208);

    // Known seats carry their checksum; any change to a seat changes it.
    state.slotsCurrent = true;
    for (unsigned i = 0; i < kSeats; ++i) state.slots[i] = {i < 4, (uint16_t)(5658 + 37 * i), 1000};
    uint8_t sum = seatsSum(state.slots);
    CHECK(sum != 0 && answer(st, q, state).seatsSum == sum);
    state.slots[7].threshold = 1001;
    CHECK(seatsSum(state.slots) != sum);
    state.slots[7].threshold = 1000;
    state.slots[7].on = true;
    CHECK(seatsSum(state.slots) != sum);

    // Statuses from older timers still decode: without the race part, the
    // power saving settings, the power, the poll's SNR and count, the
    // checksum, and the levels.
    uint8_t buf[sx::kMaxPayload];
    size_t n = st.reply(q, state, 9, buf, sizeof buf);
    lorapkt::Packet pkt;
    CHECK(lorapkt::decode(buf, n, pkt));
    CHECK(decodeReply(pkt, r) && r.havePower && r.haveSaving && r.saving.restMin == 15 && r.saving.gpsSleep &&
          r.haveRace);
    CHECK(r.power.batPct.value == state.power.batPct.value);   // the timer's own estimate
    // Newer timers may append fields after kStatusBody: older base stations keep decoding what they know.
    lorapkt::Packet longer = pkt;
    longer.body[longer.len++] = 0xAB;
    longer.body[longer.len++] = 0x55;
    longer.body[longer.len++] = 0x07;
    CHECK(decodeReply(longer, r) && r.havePower && r.haveSaving && r.haveRace &&
          r.power.batPct.value == state.power.batPct.value);
    CHECK(r.givesOlder && r.goesNear && r.haveBad && r.badCrc == 0x55 && r.badHeader == 0x07);
    longer.body[pkt.len] = 0xAA;   // bit 0: takes kCmdNear
    CHECK(decodeReply(longer, r) && r.givesOlder && !r.goesNear);
    // What firmware up to alpha.25 says of kCmdNear does not count.
    CHECK(decodeReply(pkt, r) && !r.goesNear && !r.haveBad);
    longer.len -= 1;   // one count alone is none
    CHECK(decodeReply(longer, r) && !r.haveBad);
    lorapkt::Packet before = pkt;
    before.body[before.len - 2] |= 0x08;
    CHECK(decodeReply(before, r) && r.givesOlder && !r.goesNear);
    pkt.len -= 1;   // before the newest saved lap
    CHECK(decodeReply(pkt, r) && r.givesOlder && !r.givesSaved && r.power.batPct.value == state.power.batPct.value);
    pkt.len -= 1;   // before what the timer can
    CHECK(decodeReply(pkt, r) && !r.givesOlder && r.power.batPct.value == state.power.batPct.value);
    pkt.len -= 1;   // before detectSum: pass detection unknown
    CHECK(decodeReply(pkt, r) && r.detectSum == 0 && r.power.batPct.value == state.power.batPct.value);
    pkt.len -= 3;   // before the refused command and the timer's health
    CHECK(decodeReply(pkt, r) && !r.haveRefused && !r.receiverStopped.known && r.power.batPct.value == state.power.batPct.value);
    pkt.len -= 1;   // before the battery percent: from the voltage instead
    CHECK(decodeReply(pkt, r) && r.haveRace && r.power.batPct.value == powerlogic::percent(r.power.batMv.value));
    pkt.len -= 7;   // before the race session's change count and UTC
    CHECK(decodeReply(pkt, r) && r.haveSaving && !r.haveRace);
    pkt.body[pkt.len - 2] = 0;   // rest_min 0: out of range, so unknown
    CHECK(decodeReply(pkt, r) && r.havePower && !r.haveSaving);
    pkt.body[pkt.len - 2] = 15;
    pkt.len -= kSavingArgs;   // before the power saving settings
    CHECK(decodeReply(pkt, r) && r.havePower && !r.haveSaving && r.gps.receiver == state.gps.receiver);
    pkt.len -= 10;
    CHECK(decodeReply(pkt, r) && r.havePollLink && r.pollsHeard == 201 && !r.havePower && !r.haveSaving);
    pkt.len -= 2;
    CHECK(decodeReply(pkt, r) && r.seatsSum == seatsSum(state.slots) && !r.havePollLink);
    pkt.len -= 1;
    CHECK(decodeReply(pkt, r) && r.haveLevels && r.levels[0] == 992 && r.seatsSum == 0);
    pkt.len -= kSeats;
    CHECK(decodeReply(pkt, r) && !r.haveLevels && r.seatsOn == 0x0B && r.waiting == 0);
}

static void testPassesAckAndResend() {
    Station st(kDefaultNet, 42);
    st.addPass(0, 1000, 900);
    st.addPass(3, 2000, 950);
    st.addPass(6, 3000, 1000);
    st.addPass(7, 3500, 1000);
    // The base has never heard this boot: oldest passes first, up to
    // kPassesPerReply a reply.
    static_assert(kPassesPerReply == 5, "the passes below");
    st.addPass(4, 3600, 1000);
    st.addPass(5, 3700, 1000);
    Reply r = answer(st, poll(0, 0));
    CHECK(r.type == lorapkt::kTypeGatePasses && r.count == 5 && r.passes[4].id == 5 && r.passes[4].seat == 4);
    CHECK(r.passes[0].id == 1 && r.passes[0].seat == 0 && r.passes[0].ms == 1000 && r.passes[0].peak == 900);
    CHECK(r.passes[1].id == 2 && r.passes[1].seat == 3);
    st.accept(poll(0, 2));   // an ack for another boot confirms nothing
    CHECK(st.waiting() == 6);
    // The reply was lost: the same ack brings the same passes again.
    st.accept(poll(42, 0));
    CHECK(answer(st, poll(42, 0)).passes[0].id == 1);
    st.accept(poll(42, 5));
    CHECK(st.waiting() == 1);
    r = answer(st, poll(42, 5));
    CHECK(r.count == 1 && r.passes[0].id == 6 && r.passes[0].seat == 5);
    st.accept(poll(42, 6));
    CHECK(st.waiting() == 0);
    CHECK(answer(st, poll(42, 6)).type == lorapkt::kTypeGateStatus);
    // An ack from before the passes held, or from the future, changes nothing.
    st.addPass(1, 4000, 800);
    st.accept(poll(42, 1));
    CHECK(st.waiting() == 1);
    st.accept(poll(42, 11));
    CHECK(st.waiting() == 1);
}

// With nothing waiting the timer answers short, and the status every
// kStatusEvery replies, or twice after something in it the base acts on.
static void testIdleAndStatus() {
    Station st(kDefaultNet, 5);
    State s;
    s.nowMs = 1000;
    std::string seen;
    for (int i = 0; i < 10; ++i, s.nowMs += 500) seen += answer(st, poll(5, 0), s).type == lorapkt::kTypeGateIdle ? 'I' : 'S';
    CHECK(seen == "SSIIISIIIS");
    uint8_t buf[sx::kMaxPayload];
    CHECK(st.reply(poll(5, 0), s, 9, buf, sizeof buf) == lorapkt::kHeader + 6);   // an idle reply: the common part only
    s.race = kRaceRunning;
    s.raceStartMs = 6000;
    seen.clear();
    for (int i = 0; i < 4; ++i) seen += answer(st, poll(5, 0), s).type == lorapkt::kTypeGateIdle ? 'I' : 'S';
    CHECK(seen == "SSII");
    // Levels and the clock alone do not hurry it.
    s.levels[2] = 3000;
    CHECK(answer(st, poll(5, 0), s).type == lorapkt::kTypeGateIdle);
    // A pass goes before both.
    st.addPass(1, 7000, 900);
    CHECK(answer(st, poll(5, 0), s).type == lorapkt::kTypeGatePasses);
}

// A new pass before every poll: the status with news goes after
// kPassesBeforeNews replies with passes, any other after kPassesBeforeStatus,
// and a pass waits for that one reply at most. With passes further apart
// nothing waits but as before.
static void testStatusBesidePasses() {
    auto run = [](Station& st, State& s, uint16_t* ack, unsigned replies, unsigned every, uint8_t cmd = kCmdNone) {
        std::string seen;
        unsigned made[64] = {};
        for (unsigned i = 0; i < replies; ++i) {
            s.nowMs += 300;
            if (i % every == 0) {
                made[st.next() % 64] = i;
                st.addPass(1, s.nowMs, 900);
            }
            Poll p = poll(st.boot(), *ack, cmd ? 9 : 0, cmd);
            p.args[0] = cmd == kCmdGetRace ? kRaceHeader : 0;
            p.argLen = cmd == kCmdGetFind || cmd == kCmdGetHeard ? 0 : cmd == kCmdGetOlder ? 2 : 1;
            st.accept(p);
            const Reply r = answer(st, p, s);
            const bool passes = r.type == lorapkt::kTypeGatePasses, status = r.type == lorapkt::kTypeGateStatus;
            seen += passes ? 'P' : status ? 'S' : r.type == lorapkt::kTypeGateIdle ? 'I' : '?';
            // A page is never promised with a reply that is not it.
            CHECK(!cmd || st.answers(p, s) == (seen.back() == '?'));
            if (status) CHECK(r.waiting == st.waiting());
            for (unsigned k = 0; passes && k < r.count; ++k) {
                CHECK(r.passes[k].id == (uint16_t)(*ack + 1));   // each once, in order
                CHECK(i - made[r.passes[k].id % 64] <= 1);
                ++*ack;
            }
        }
        return seen;
    };
    State s;
    s.slotsCurrent = s.detectCurrent = true;
    Station st(kDefaultNet, 5);
    uint16_t ack = 0;
    // Until nothing waits and a status that was only due has just gone. Then there is news.
    auto newsAfterRest = [&] {
        for (uint8_t type = 0, last = 0; type != lorapkt::kTypeGateStatus || last != lorapkt::kTypeGateIdle;) {
            st.accept(poll(st.boot(), ack));
            const Reply r = answer(st, poll(st.boot(), ack), s);
            if (r.type == lorapkt::kTypeGatePasses) ack = (uint16_t)(ack + r.count);
            last = type, type = r.type;
        }
        s.race = s.race == kRaceRunning ? kRaceStopped : kRaceRunning;
    };
    const std::string twelve(12, 'P');
    CHECK(run(st, s, &ack, 37, 1) == "PPPSPPPS" + twelve + "S" + twelve + "SPPP");
    newsAfterRest();
    CHECK(run(st, s, &ack, 10, 1) == "PPPSPPPSPP");
    // The base station has started again: it knows nothing of the timer yet.
    st.accept(poll(0, 0));
    CHECK(st.again());
    CHECK(answer(st, poll(0, 0), s).type == lorapkt::kTypeGateStatus);
    CHECK(answer(st, poll(st.boot(), ack), s).type == lorapkt::kTypeGateStatus);
    st.accept(poll(st.boot(), ack));
    CHECK(!st.waiting());
    // Asked for a page meanwhile: that waits for the passes, as before.
    for (uint8_t cmd : {kCmdGetRace, kCmdGetDetect, kCmdGetFind, kCmdGetHeard, kCmdGetOlder, kCmdGetSaved, kCmdGetModes}) {
        SavedPage page;
        newsAfterRest();
        s.saved = &page;
        CHECK(run(st, s, &ack, 10, 1, cmd) == "PPPSPPPSPP");
        s.saved = nullptr;
    }
    // The passes further apart.
    newsAfterRest();
    CHECK(run(st, s, &ack, 12, 2) == "PSPSPIPIPIPS");
    newsAfterRest();
    CHECK(run(st, s, &ack, 12, 6) == "PSSIIIPSIIIS");
}

static void testOverflowDropsOldest() {
    Station st(kDefaultNet, 1);
    CHECK(st.next() == 1 && !st.kept(0) && !st.kept(1));
    for (unsigned i = 0; i < Station::kKept + 3; ++i) st.addPass(0, i, 0);
    CHECK(st.next() == Station::kKept + 4 && !st.kept(3) && !st.kept(st.next()) && st.kept(4)->ms == 3 && st.kept(4)->id == 4 &&
          st.kept(Station::kKept + 3)->ms == Station::kKept + 2);
    CHECK(st.waiting() == Station::kKept && st.dropped() == 3);
    CHECK(answer(st, poll(1, 0)).passes[0].id == 4);
    st.accept(poll(1, Station::kKept + 3));
    CHECK(st.waiting() == 0);
}

static void testCommandsOnce() {
    Station st(kDefaultNet, 5);
    CHECK(!st.accept(poll(5, 0, 0, kCmdNone)));
    Poll start = poll(5, 0, 1, kCmdRaceStart);
    start.args[0] = 0xB8, start.args[1] = 0x0B;   // 3000 ms
    start.argLen = 2;
    uint16_t delay = 0;
    CHECK(raceStartDelay(start, &delay) && delay == 3000);
    CHECK(st.accept(start));
    st.done(start);
    CHECK(answer(st, start).cmdAck == 1);
    CHECK(!st.accept(start));                          // a resend is not carried out twice
    CHECK(st.accept(poll(5, 0, 2, kCmdRaceStop)));     // the next one is
    CHECK(!st.accept(poll(5, 0, 0, kCmdRaceStop)));    // sequence 0 never is
}

static void testSlots() {
    Station st(kDefaultNet, 5);
    st.addPass(0, 1, 1);   // a slot request is answered before passes
    State s;
    for (unsigned i = 0; i < kSeats; ++i) s.slots[i] = {i % 2 == 0, (uint16_t)(5658 + i), (uint16_t)(1000 + i)};
    Poll p = poll(5, 0, 3, kCmdGetSlots);
    p.args[0] = 4;
    p.argLen = 1;
    CHECK(answer(st, p, s).type == lorapkt::kTypeGatePasses);   // seats not current: no slots
    s.slotsCurrent = true;
    Reply r = answer(st, p, s);
    CHECK(r.type == lorapkt::kTypeGateSlots && r.first == 4);
    CHECK(r.slots[0].on && r.slots[0].mhz == 5662 && r.slots[0].threshold == 1004);
    CHECK(!r.slots[1].on && r.slots[3].mhz == 5665);
    p.args[0] = 2;   // not a page start: passes instead
    CHECK(answer(st, p, s).type == lorapkt::kTypeGatePasses);
}

// Answers until the timer sends its status.
static Reply nextStatus(Station& st, const State& state) {
    Reply r;
    for (unsigned i = 0; i <= kStatusEvery; ++i)
        if ((r = answer(st, poll(5, 0, 0, kCmdNone), state)).type == lorapkt::kTypeGateStatus) break;
    return r;
}

// Who flies: a status says that it changed, and the list is asked for.
static void testHeard() {
    Station st(kDefaultNet, 5);
    State s;
    CHECK(!nextStatus(st, s).listens);   // nothing there to listen with
    s.heard.works = true;
    CHECK(nextStatus(st, s).listens && !nextStatus(st, s).heard.on);
    s.heard.on = true;
    s.heard.changes = 6;
    s.heard.count = who::kMost;
    for (unsigned i = 0; i < who::kMost; ++i) s.heard.items[i] = {(uint16_t)(5362 + 60 * i), (uint8_t)(10 * i), (uint8_t)(200 + i), 7000 * i};
    Reply r = answer(st, poll(5, 0, 0, kCmdNone), s);   // at once
    CHECK(r.type == lorapkt::kTypeGateStatus && r.heard.on && r.heard.changes == 2 && r.givesOlder && !r.heard.count);
    r = answer(st, poll(5, 0, 9, kCmdGetHeard), s);
    CHECK(r.type == lorapkt::kTypeGateHeard && r.heard.on && r.heard.changes == 2 && r.heard.count == who::kMost);
    for (unsigned i = 0; i < who::kMost; ++i) {
        const who::View::Item &a = r.heard.items[i], &b = s.heard.items[i];
        CHECK(a.mhz == b.mhz && a.db == std::min<int>(63, b.db) && a.ago == b.ago);
        CHECK(heardSince(a.sinceMs, 60000) == b.sinceMs / 2000 * 2000);
    }
    // After more than 36 hours, and over the clock's end.
    CHECK(heardSince((uint16_t)(200000000u / 2000), 200000000u + 90000) == 200000000u);
    st.addPass(1, 1000, 2000);
    CHECK(answer(st, poll(5, 0, 10, kCmdGetHeard), s).type == lorapkt::kTypeGatePasses);   // a pass goes first
    uint8_t buf[sx::kMaxPayload];
    lorapkt::Packet pkt;
    Station other(kDefaultNet, 5);
    CHECK(lorapkt::decode(buf, other.reply(poll(5, 0, 9, kCmdGetHeard), s, 1, buf, sizeof buf), pkt) && decodeReply(pkt, r));
    --pkt.len;
    CHECK(!decodeReply(pkt, r));
}

static void testPower() {
    // The battery as the status carries it.
    Station st(kDefaultNet, 5);
    State state;
    hw::Power& p = state.power;
    p.poeMv.set(300);
    p.sysMv.set(3700);
    p.batMv.set(3711);
    p.batPct.set(22);   // the gauge's, not the voltage's (percent(3711) is about 29)
    p.source = hw::Source::Battery;
    p.charge = hw::Charge::None;
    p.chargeMa.set(0);
    p.faults.set(0x40);
    p.low = false;
    p.turningOff = true;
    p.settings = {false, 512, 4096};
    p.battery.set(true);
    p.tempC.set(-3.6f);
    p.cold = true;
    p.tsPct.set(50.0f);
    Reply r = answer(st, poll(5, 0, 0, kCmdNone), state);
    CHECK(r.type == lorapkt::kTypeGateStatus && r.havePower);
    const hw::Power& q = r.power;
    CHECK(q.batMv.value == 3720 && q.batPct.value == 22);   // to 20 mV; the percent as the timer said
    CHECK(!q.poeMv.known && !q.sysMv.known && !q.vbusMv.known);                  // not carried
    CHECK(q.source == hw::Source::Battery && q.charge == hw::Charge::None && !q.low && q.turningOff);
    CHECK(q.chargeMa.value == 0 && q.faults.value == 0x40);
    CHECK(!q.settings.charge && q.settings.maxMa == 512 && q.settings.fullMv == 4096);
    CHECK(q.battery.known && q.battery.value && q.tempC.value == -4.0f && q.cold && !q.tsPct.known);
    CHECK(!q.hot && !q.throttled);
    // Charging on USB, low, a current over what a byte holds.
    p.source = hw::Source::Usb;
    p.charge = hw::Charge::Fast;
    p.chargeMa.set(20000);
    p.low = true;
    p.turningOff = false;
    p.settings = {true, 1024, 4208};
    r = nextStatus(st, state);
    CHECK(r.type == lorapkt::kTypeGateStatus && r.power.source == hw::Source::Usb);
    CHECK(r.power.charge == hw::Charge::Fast && r.power.chargeMa.value == 255 * 50 && r.power.low);
    CHECK(!r.power.turningOff && r.power.settings.charge && r.power.settings.maxMa == 1024 && r.power.settings.fullMv == 4208);
    // A battery not fitted, a hot timer; then neither known.
    p.battery.set(false);
    p.tempC.set(200.0f);
    p.cold = false;
    p.hot = p.throttled = true;
    r = nextStatus(st, state);
    CHECK(r.power.battery.known && !r.power.battery.value && r.power.tempC.value == 127.0f && !r.power.cold);
    CHECK(r.power.hot && r.power.throttled);
    p.hot = p.throttled = false;
    p.battery = hw::Opt<bool>();
    p.tempC = hw::Opt<float>();
    r = nextStatus(st, state);
    CHECK(!r.power.battery.known && !r.power.tempC.known);

    // The power command, both ways, and refused out of range.
    Poll c = poll(5, 0, 3, kCmdPower);
    uint8_t args[kPowerArgs];
    powerArgs(hw::PowerSettings{false, 768, 4096}, args);
    memcpy(c.args, args, sizeof args);
    c.argLen = sizeof args;
    hw::PowerSettings got;
    Poll d = overAir(c);
    CHECK(powerArgs(d, got) && !got.charge && got.maxMa == 768 && got.fullMv == 4096);
    powerArgs(hw::PowerSettings{true, 2048, 4208}, args);   // more current than the cells may take
    memcpy(d.args, args, sizeof args);
    CHECK(!powerArgs(d, got));
    powerArgs(hw::PowerSettings{true, 1024, 4400}, args);
    memcpy(d.args, args, sizeof args);
    CHECK(!powerArgs(d, got));
    powerArgs(hw::PowerSettings{true, 1024, 4208}, args);
    memcpy(d.args, args, sizeof args);
    d.args[0] = 2;
    CHECK(!powerArgs(d, got));
    d.args[0] = 1;
    CHECK(powerArgs(d, got));
    d.argLen = 4;
    CHECK(!powerArgs(d, got));
    d.argLen = kPowerArgs;
    d.cmd = kCmdSetSlot;
    CHECK(!powerArgs(d, got));

    // The power saving command, both ways, and refused out of range.
    Poll e = poll(5, 0, 4, kCmdSaving);
    uint8_t sv[kSavingArgs];
    hw::SavingSettings want;
    want.rest = false;
    want.restMin = 240;
    want.looksPerS = 8;
    want.ethOff = true;
    want.gpsSleep = false;
    savingArgs(want, sv);
    memcpy(e.args, sv, sizeof sv);
    e.argLen = sizeof sv;
    hw::SavingSettings v;
    Poll f = overAir(e);
    CHECK(savingArgs(f, v) && !v.rest && v.restMin == 240 && v.looksPerS == 8 && v.ethOff && !v.gpsSleep);
    hw::SavingSettings defaults;
    savingArgs(defaults, sv);
    memcpy(f.args, sv, sizeof sv);
    CHECK(savingArgs(f, v) && v.rest && v.restMin == 15 && v.looksPerS == 4 && v.ethOff && v.gpsSleep);
    f.args[1] = 0;   // rest_min 0
    CHECK(!savingArgs(f, v));
    f.args[1] = 241;
    CHECK(!savingArgs(f, v));
    f.args[1] = 15;
    f.args[2] = 9;   // looks
    CHECK(!savingArgs(f, v));
    f.args[2] = 4;
    f.args[0] |= 0x08;   // an unknown flag
    CHECK(!savingArgs(f, v));
    f.args[0] = 0x07;
    CHECK(savingArgs(f, v));
    f.argLen = 2;
    CHECK(!savingArgs(f, v));
    f.argLen = kSavingArgs;
    f.cmd = kCmdPower;
    CHECK(!savingArgs(f, v));
    hw::SavingSettings big;
    big.restMin = 1000;   // carried clamped, then refused
    savingArgs(big, sv);
    CHECK(sv[1] == 255);
}

// A command refused is said, with why, in the reply to it, and the next
// status; so is the 5.8 GHz receiver's state.
static void testRefusalAndHealth() {
    Station st(kDefaultNet, 5);
    State s;
    Reply r = answer(st, poll(5, 0), s);
    answer(st, poll(5, 0), s);
    CHECK(r.haveRefused && r.refusedSeq == 0 && r.refused == Refusal::None && !r.receiverStopped.known);
    Poll p = poll(5, 0, 7, kCmdRaceStart);
    CHECK(st.accept(p));
    st.refuse(p, Refusal::RoundOn);
    st.done(p);
    for (int i = 0; i < 2; ++i) {
        r = answer(st, i ? poll(5, 0) : p, s);
        CHECK(r.type == lorapkt::kTypeGateStatus && r.cmdAck == 7 && r.refusedSeq == 7 && r.refused == Refusal::RoundOn);
    }
    CHECK(answer(st, poll(5, 0), s).type == lorapkt::kTypeGateIdle);
    s.receiverStopped.set(true);
    r = answer(st, poll(5, 0), s);   // said at once
    CHECK(r.type == lorapkt::kTypeGateStatus && r.receiverStopped.known && r.receiverStopped.value);
    s.receiverStopped.set(false);
    r = answer(st, poll(5, 0), s);
    CHECK(r.receiverStopped.known && !r.receiverStopped.value && !r.resting);
    s.resting = true;
    s.receiverStopped = hw::Opt<bool>();
    r = answer(st, poll(5, 0), s);
    CHECK(r.type == lorapkt::kTypeGateStatus && r.resting && !r.receiverStopped.known);
    for (unsigned k = 0; k < 256; ++k) CHECK(refusalText((Refusal)k)[0]);
}

// Waiting passes go before the race session and pass detection: the command is not done until
// its own reply goes out.
// A start on its way while the timer restarted is not for the new start.
static void testStartOfOtherBoot() {
    Station st(kDefaultNet, 42);
    CHECK(!st.accept(poll(41, 0, 5, kCmdRaceStart)));
    CHECK(st.accept(poll(42, 0, 5, kCmdRaceStart)));
    CHECK(!st.accept(poll(41, 0, 5, kCmdRestart)) && st.accept(poll(42, 0, 5, kCmdRestart)));
    CHECK(st.accept(poll(41, 0, 5, kCmdRaceStop)));   // the others as before
}

static void testPassesBeforeRace() {
    Station st(kDefaultNet, 5);
    State s;
    Poll p = poll(5, 0, 3, kCmdGetRace);
    p.args[0] = kRaceHeader;
    p.argLen = 1;
    CHECK(st.answers(p, s) && answer(st, p, s).type == lorapkt::kTypeGateRace);
    st.addPass(0, 1000, 900);
    CHECK(!st.answers(p, s) && answer(st, p, s).type == lorapkt::kTypeGatePasses);
    p.ack = 1;
    st.accept(p);
    CHECK(st.answers(p, s) && answer(st, p, s).type == lorapkt::kTypeGateRace);

    // So with pass detection, which must also be known.
    p.cmd = kCmdGetDetect;
    p.args[0] = 0;
    CHECK(!st.answers(p, s));
    s.detectCurrent = true;
    CHECK(st.answers(p, s) && answer(st, p, s).type == lorapkt::kTypeGateDetect);
    st.addPass(0, 2000, 900);
    CHECK(!st.answers(p, s) && answer(st, p, s).type == lorapkt::kTypeGatePasses);
}

// The top of a hump held back goes in the byte of the exit, which only a seat
// with a threshold has. A timer from before it leaves the byte 0: none is
// known. A base station from before it shows the top as the exit.
static void testHeldTop() {
    detect::Common common;
    detect::SeatView views[kSeats] = {};
    for (detect::SeatView& v : views) v.enter = v.exit = v.heldTop = v.floor = v.peak = NAN;
    common.mode = detect::Mode::Auto;
    views[1].enter = 2560, views[1].peak = 3072, views[1].held = 1, views[1].heldTop = 2415;
    views[2].enter = 2560, views[2].peak = 3072;
    State s;
    auto sent = [&](unsigned seat) {
        Station st(kDefaultNet, 5);
        Poll p = poll(5, 0, 3, kCmdGetDetect);
        p.args[0] = 0, p.argLen = 1;
        s.detectCurrent = true;
        const Reply r = answer(st, p, s);
        CHECK(r.type == lorapkt::kTypeGateDetect);
        return seatView(r.detect.seats[seat]);
    };
    s.detect = packDetect(common, views);
    detect::SeatView v = sent(1);
    CHECK(v.held == 1 && fabs(v.heldTop - 2415) <= 8 && isnan(v.exit) && v.enter == 2560 && v.peak == 3072);
    CHECK(s.detect.seats[1].exit == 151);   // what an older base station takes for the exit
    CHECK(isnan(sent(2).heldTop) && isnan(sent(2).exit));
    // From a timer before it.
    s.detect.seats[1].exit = 0;
    v = sent(1);
    CHECK(v.held == 1 && isnan(v.heldTop) && isnan(v.exit) && v.enter == 2560);

    common.mode = detect::Mode::Manual;
    views[1] = views[2];
    views[1].enter = 2560, views[1].exit = 2400, views[1].atThreshold = true;
    s.detect = packDetect(common, views);
    v = sent(1);
    CHECK(v.exit == 2400 && isnan(v.heldTop) && v.atThreshold);
}

// A base station that starts again names no boot: it gets the passes still
// kept again, those it had confirmed too, and they do not count as dropped.
static void testKeptPassesAgain() {
    for (unsigned made : {0u, 3u, 255u, 256u, 257u, 700u, 65535u, 65536u, 70000u}) {
        Station st(kDefaultNet, 5);
        uint16_t id = 0;
        for (unsigned i = 0; i < made; ++i) {
            st.addPass((uint8_t)(i % 8), i + 1, 0);
            st.accept(poll(5, ++id));
        }
        CHECK(st.waiting() == 0);
        st.accept(poll(0, 0));
        unsigned kept = made < Station::kKept ? made : Station::kKept;
        CHECK(st.waiting() == kept && st.unsent() == 0);
        if (!made) continue;
        CHECK(st.again() && answer(st, poll(0, 0)).type == lorapkt::kTypeGateStatus);
        CHECK(answer(st, poll(5, 0)).type == lorapkt::kTypeGateStatus);   // twice, in case one is lost
        Reply r = answer(st, poll(5, 0));
        CHECK(r.passes[0].ms == made - kept + 1 && r.passes[0].id == (uint16_t)(made - kept + 1));
        st.accept(poll(0, 0));   // the reply was lost: the same again
        CHECK(st.waiting() == kept);
        st.addPass(0, 1, 0);
        CHECK(st.dropped() == 0 && st.unsent() == 1);
        st.accept(poll(5, (uint16_t)(id + 1)));
        CHECK(st.waiting() == 0);
    }
}

static Reply ask(Station& st, const Poll& p) {
    st.accept(p);
    return answer(st, p);
}
static Reply nextStatusAfter(Station& st, uint16_t ack) {
    Reply r = ask(st, poll(77, ack));
    for (int i = 0; i < 8 && r.type != lorapkt::kTypeGateStatus; ++i) r = ask(st, poll(77, ack));
    CHECK(r.type == lorapkt::kTypeGateStatus && r.givesOlder);
    return r;
}

constexpr size_t kFullPage = lorapkt::kHeader + 56;   // four records, on the air

// The laps saved on the timer's flash: what the status says of them, and a
// page of them, which waits for everything else.
static void testSavedLaps() {
    using laps::Kind;
    State s;
    s.givesSaved = true, s.savedAt = 0xA7;
    Station st(kDefaultNet, 77);
    st.accept(poll(0, kNewestFirst));
    SavedPage page;
    page.before = 0x01020304, page.area = laps::kAreas, page.first = 0x01020303, page.clearing = true;
    page.count = 4;
    for (unsigned i = 0; i < 4; ++i) page.records[i] = laps::passRecord(4242, (uint16_t)(60000 + i), (uint8_t)(i * 2), 0xFEDCBA00 + i, (uint16_t)(4095 - i), (uint16_t)(5917 - i));
    s.saved = &page;
    Poll p = poll(77, 0, 9, kCmdGetSaved);
    p.argLen = 4;
    laps::Place asked;
    CHECK(savedArgs(p, &asked) && !clearSavedArgs(p, nullptr, nullptr));
    auto reply = [&](size_t* size = nullptr) {
        uint8_t air[sx::kMaxPayload];
        lorapkt::Packet pkt;
        Reply r;
        const size_t n = st.reply(p, s, 1, air, sizeof air);
        CHECK(n && n <= kLongestReply && lorapkt::decode(air, n, pkt) && decodeReply(pkt, r));
        if (size) *size = n;
        return r;
    };
    // The news first, and a pass.
    CHECK(!st.answers(p, s));
    Reply r = reply();
    CHECK(r.type == lorapkt::kTypeGateStatus && r.givesSaved && r.savedAt == 0xA7 && r.givesOlder);
    reply();
    st.addPass(1, 5, 9);
    CHECK(!st.answers(p, s) && reply().type == lorapkt::kTypeGatePasses);
    st.accept(poll(77, 1));
    CHECK(st.answers(p, s));
    size_t size;
    r = reply(&size);
    CHECK(r.type == lorapkt::kTypeGateSaved && size == kFullPage && r.saved.before == page.before && r.saved.area == laps::kAreas && r.saved.first == page.first);
    CHECK(r.saved.clearing && !r.saved.missing && r.saved.count == 4);
    for (unsigned i = 0; i < 4; ++i) CHECK(r.saved.records[i] == page.records[i]);
    // The others are as long.
    racelogic::Round round;
    round.n = 3, round.laps = 50, round.startMs = 7;
    page.clearing = false, page.missing = true;
    page.records[1] = laps::roundRecord(4242, round, false), page.records[2] = laps::loanRecord(4242, 5, true);
    r = reply(&size);
    CHECK(r.saved.count == 4 && size == kFullPage && !r.saved.clearing && r.saved.missing);
    for (unsigned i = 0; i < 4; ++i) CHECK(r.saved.records[i] == page.records[i]);
    // Far below the place asked for, from further than can be said (its laps
    // began anew: never the place asked for), and the newest.
    page.before = page.first + 0xFFFE;
    CHECK(reply().saved.before == page.before);
    page.before = page.first + 0x123456;
    CHECK(reply().saved.before == page.first + 0xFFFF);
    page.before = 0;
    r = reply();
    CHECK(!r.saved.before && r.saved.first == page.first && r.saved.count == 4);
    // None before it, and none at all.
    page.count = 0, page.first = 0, page.before = 0x01020304;
    r = reply();
    CHECK(r.type == lorapkt::kTypeGateSaved && !r.saved.count && r.saved.before == page.before && !r.saved.first);
    page.before = 0;
    CHECK(!reply().saved.before);
    // Not read: whatever else it has, and the command stays.
    s.saved = nullptr;
    CHECK(!st.answers(p, s) && reply().type != lorapkt::kTypeGateSaved);
    // Garbage in it.
    page.records[0] = laps::passRecord(4242, 1, 2, 3, 4, 5658);
    page.count = 1, page.first = 5, page.before = 6;
    s.saved = &page;
    uint8_t air[sx::kMaxPayload];
    lorapkt::Packet pkt;
    lorapkt::decode(air, st.reply(p, s, 1, air, sizeof air), pkt);
    auto bad = [&](unsigned at, uint8_t v) {
        lorapkt::Packet q = pkt;
        q.body[at] = v;
        return !decodeReply(q, r);
    };
    // Its area, first place, how far above it was asked, and the record's kind.
    CHECK(decodeReply(pkt, r) && r.saved.before == 6 && bad(8, 0) && bad(8, 255) && bad(16, 0) && bad(16, 0x80) && bad(16, 0x10) == false);
    --pkt.len;
    CHECK(!decodeReply(pkt, r));
    uint8_t args[kClearSavedArgs];
    clearSavedArgs(0x1234, 0xCAFEBABE, args);
    p.cmd = kCmdClearSaved, p.argLen = sizeof args;
    memcpy(p.args, args, sizeof args);
    uint16_t area;
    laps::Place to;
    CHECK(clearSavedArgs(p, &area, &to) && area == 0x1234 && to == 0xCAFEBABE && !savedArgs(p, &to));
    // The time for them.
    laps::Record date, got;
    CHECK(laps::dateRecord(4242, 0xFEDCBA98, 1798012345678, 1, &date));
    uint8_t time[kTimeArgs];
    timeArgs(date, time);
    p.cmd = kCmdTime, p.argLen = sizeof time;
    memcpy(p.args, time, sizeof time);
    CHECK(timeArgs(p, &got) && got == date);
    for (uint8_t from : {0, 4, 255}) {
        p.args[kTimeArgs - 1] = from;
        CHECK(!timeArgs(p, &got));
    }
    p.args[kTimeArgs - 1] = 3;
    CHECK(timeArgs(p, &got) && --p.argLen && !timeArgs(p, &got));
}

// The power modes: the same page under a type of its own, with records of its own.
static void testModes() {
    State s;
    Station st(kDefaultNet, 77);
    st.accept(poll(77, 0));
    SavedPage page;
    page.before = 600, page.area = 9, page.first = 599, page.count = 4, page.missing = true;
    for (unsigned i = 0; i < 4; ++i) {
        laps::Record& r = page.records[i];
        r.kind = i == 1 ? laps::Kind::Battery : i == 2 ? laps::Kind::Date : laps::Kind::Mode;
        r.low = 4, r.more = (uint8_t)(200 + i), r.start = 4242, r.number = 150, r.value = 0x8123, r.ms = 0xFEDCBA00 - i;
    }
    s.saved = &page;
    Poll p = poll(77, 0, 9, kCmdGetModes);
    p.argLen = 4;
    laps::Place asked;
    CHECK(savedArgs(p, &asked) && !asked);
    uint8_t air[sx::kMaxPayload];
    lorapkt::Packet pkt;
    Reply r;
    const auto reply = [&] {
        size_t n = st.reply(p, s, 1, air, sizeof air);
        CHECK(n && n <= kLongestReply && lorapkt::decode(air, n, pkt) && decodeReply(pkt, r));
        return n;
    };
    reply();
    CHECK(r.type == lorapkt::kTypeGateStatus && !r.givesModes && !r.givesSaved);
    s.givesModes = true;
    reply();
    CHECK(r.type == lorapkt::kTypeGateStatus && r.givesModes && !r.givesSaved && r.givesOlder && !r.goesNear);
    CHECK(st.answers(p, s) && reply() == kFullPage);
    CHECK(r.type == lorapkt::kTypeGateModes && r.saved.before == 600 && r.saved.first == 599 && r.saved.area == 9 && r.saved.missing && r.saved.count == 4);
    for (unsigned i = 0; i < 4; ++i) CHECK(r.saved.records[i] == page.records[i]);
    // Neither has a record of the other's.
    CHECK((pkt.type = lorapkt::kTypeGateSaved, !decodeReply(pkt, r)));
    page.records[3] = laps::passRecord(4242, 1, 2, 3, 4, 5658);
    CHECK(lorapkt::decode(air, st.reply(p, s, 1, air, sizeof air), pkt) && !decodeReply(pkt, r));
}

// The newest first, and those before them when asked for.
static void testOlderPasses() {
    auto older = [](Station& st, uint16_t ack, uint16_t before) {
        Poll p = poll(77, ack, 9, kCmdGetOlder);
        p.argLen = 2;
        p.args[0] = (uint8_t)before, p.args[1] = (uint8_t)(before >> 8);
        st.accept(p);
        const bool can = st.answers(p, State());
        const Reply r = ask(st, p);
        CHECK(can == (r.type == lorapkt::kTypeGateOlder));
        return r;
    };
    Station st(kDefaultNet, 77);
    for (unsigned i = 1; i <= 300; ++i) st.addPass((uint8_t)(i % 8), i, 5);
    // None confirmed: none is left for later.
    st.accept(poll(0, kNewestFirst));
    Reply r = answer(st, poll(77, 0));
    CHECK(r.type == lorapkt::kTypeGatePasses && r.passes[0].id == 45 && st.waiting() == 256);
    ask(st, poll(77, 292));
    // 8 not confirmed: they and no more.
    st.accept(poll(0, kNewestFirst));
    CHECK(st.waiting() == 8 && st.unsent() == 8);
    r = answer(st, poll(77, 0));
    CHECK(r.count == 5 && r.passes[0].id == 293);
    CHECK(nextStatusAfter(st, 300).olderKept && st.waiting() == 0);
    st.accept(poll(0, kNewestFirst));
    CHECK(st.waiting() == 5 && st.unsent() == 0);
    // The question waits for the passes that wait.
    r = older(st, 0, 296);
    CHECK(r.type != lorapkt::kTypeGateOlder);
    // And for the news: a round that began would else be known after them all.
    CHECK(older(st, 300, 296).type == lorapkt::kTypeGateStatus);
    r = older(st, 300, 296);
    CHECK(r.type == lorapkt::kTypeGateOlder && r.count == 5 && r.passes[0].id == 291 && r.passes[4].id == 295 && r.passes[4].ms == 295);
    st.addPass(3, 1000, 5);
    r = older(st, 300, 291);
    CHECK(r.type == lorapkt::kTypeGatePasses && r.count == 1 && r.passes[0].id == 301);
    // The oldest it keeps is 46 now.
    r = older(st, 301, 49);
    CHECK(r.type == lorapkt::kTypeGateOlder && r.count == 3 && r.passes[0].id == 46);
    for (uint16_t none : {46, 45, 1, 0, 303, 60000}) CHECK(older(st, 301, none).type == lorapkt::kTypeGateOlder && !older(st, 301, none).count);
    CHECK(older(st, 301, 302).count == 5);
    // Its owner had not read them all when friends took it: there still are more, not for the friends, and none twice.
    Station lent(kDefaultNet, 77);
    for (unsigned i = 1; i <= 20; ++i) lent.addPass(0, i, 5);
    lent.accept(poll(77, 20));
    lent.accept(poll(0, kNewestFirst));
    CHECK(nextStatusAfter(lent, 20).olderKept);
    for (int friends = 0; friends < 2; ++friends) {
        lent.serve(true);
        lent.accept(poll(0, kNewestFirst));
        lent.addPass(0, 21 + friends, 5);
        CHECK(!nextStatusAfter(lent, (uint16_t)(21 + friends)).olderKept);
    }
    lent.serve(false);
    CHECK(ask(lent, poll(77, 20)).passes[0].id == 21 && nextStatusAfter(lent, 22).olderKept && !lent.waiting());
    do r = older(lent, 22, 16);
    while (r.type == lorapkt::kTypeGateStatus);
    CHECK(r.type == lorapkt::kTypeGateOlder && r.count == 5 && r.passes[4].id == 15);
    // Those from before a race that no base station has had go along with it.
    Station had(kDefaultNet, 78);
    for (unsigned i = 1; i <= 20; ++i) had.addPass(0, i, 5);
    had.accept(poll(78, 8));
    const uint32_t raceFrom = 15;
    for (uint16_t ack : {(uint16_t)0, kNewestFirst}) {
        had.accept(poll(0, ack), &raceFrom);
        CHECK(had.waiting() == (ack ? 12 : 13) && had.unsent() == 12);   // of all, from the last one had
    }
    had.accept(poll(78, 20));
    had.accept(poll(0, 0), &raceFrom);
    CHECK(had.waiting() == 7);   // the race's, and the one before
}

static void testGps() {
    Station st(kDefaultNet, 6);
    State state;
    Reply r = nextStatus(st, state);   // not running
    CHECK(r.havePower && r.gps.receiver == hw::GpsReceiver::Unknown && !r.gps.sats.known && !r.gps.inView.known);
    state.gps.receiver = hw::GpsReceiver::Ok;
    state.gps.fix = true;
    state.gps.sats.set(40);     // more than five bits hold
    state.gps.inView.set(300);
    r = nextStatus(st, state);
    CHECK(r.gps.receiver == hw::GpsReceiver::Ok && r.gps.fix && r.gps.sats.value == 31 && r.gps.inView.value == 254);
    state.gps.receiver = hw::GpsReceiver::Silent;
    state.gps.fix = false;
    state.gps.sats.set(0);
    state.gps.inView = hw::Opt<int>();
    r = nextStatus(st, state);
    CHECK(r.gps.receiver == hw::GpsReceiver::Silent && !r.gps.fix && r.gps.sats.value == 0 && !r.gps.inView.known);
}

static void testRefused() {
    Poll p = poll(1, 0, 1, kCmdSetSlot);
    const uint8_t badMhz[] = {0, 1, 0x10, 0x27, 0, 0, 255};   // 10000 MHz
    memcpy(p.args, badMhz, sizeof badMhz);
    p.argLen = sizeof badMhz;
    SetSlot s;
    CHECK(!setSlotArgs(p, s));
    p.args[1] = 0;   // off: the frequency does not matter
    CHECK(setSlotArgs(p, s) && !s.on);
    p.args[0] = 8;   // no ninth seat
    CHECK(!setSlotArgs(p, s));
    p.args[0] = 0, p.args[6] = 90;   // gain over 89
    CHECK(!setSlotArgs(p, s));
    p.argLen = 6;
    CHECK(!setSlotArgs(p, s));

    p.argLen = kMaxArgs + 1;
    uint8_t buf[sx::kMaxPayload];
    CHECK(encodePoll(p, 0, buf, sizeof buf) == 0);
    p.argLen = kMaxArgs;
    CHECK(encodePoll(p, 0, buf, sizeof buf) == sx::kMaxPayload - 4);   // room for a tag (seal.h)

    // A packet of another type, a short one, or network 0 is not a poll.
    lorapkt::Packet pkt;
    pkt.type = lorapkt::kTypeTest;
    pkt.len = 8;
    Poll q;
    CHECK(!decodePoll(pkt, q));
    pkt.type = lorapkt::kTypeGatePoll;
    CHECK(!decodePoll(pkt, q));   // net 0
    pkt.len = 7;
    pkt.body[0] = 1;
    CHECK(!decodePoll(pkt, q));
    // A reply whose length does not match its type is refused.
    Reply r;
    pkt.type = lorapkt::kTypeGatePasses;
    pkt.len = 7;
    pkt.body[6] = 1;   // says one pass, has none
    CHECK(!decodeReply(pkt, r));
    pkt.type = lorapkt::kTypeGateStatus;
    CHECK(!decodeReply(pkt, r));
    pkt.type = lorapkt::kTypeGatePoll;
    CHECK(!decodeReply(pkt, r));
}

// The race session: its change count and UTC in the status, its pages on
// request, and the race commands' arguments.
static void testRace() {
    racelogic::Round rounds[5];
    for (unsigned i = 0; i < 5; ++i) {
        rounds[i].n = (uint16_t)(10 + i);
        rounds[i].final = i == 4;
        rounds[i].endBy = i == 1 ? racelogic::EndBy::Time : racelogic::EndBy::Laps;
        rounds[i].laps = (uint8_t)(3 + i);
        rounds[i].mins = 2;
        rounds[i].holeshot = i != 2;
        rounds[i].minLapDs = 35;
        rounds[i].startMs = 100000 * (i + 1);
        rounds[i].endMs = i == 4 ? 0 : 100000 * (i + 1) + 60000;
    }
    State s;
    s.nowMs = 5000;
    s.utcMs = 1797811200123ULL;   // 2026-12-21 at noon UTC and 123 ms
    s.session.state = racelogic::State::Running;
    s.session.format.endBy = racelogic::EndBy::Time;
    s.session.format.holeshot = false;
    s.session.format.rank = racelogic::Rank::Best3;
    s.session.format.mins = 4;
    s.session.format.autoS = 90;
    s.session.format.delayMinS = 1;
    s.session.format.delayMaxS = 7;
    s.session.format.minLapDs = 42;
    s.session.nextMs = 0;
    s.session.count = 5;
    s.session.rounds = rounds;
    s.session.changes = 300;
    s.session.id = 7;

    Station st(kDefaultNet, 9);
    uint8_t buf[sx::kMaxPayload];
    CHECK(st.reply(poll(9, 0), s, 1, buf, sizeof buf) == kStatusBytes);
    // A change to the session sends the status again at once.
    s.session.changes = 301;
    Reply r = answer(st, poll(9, 0), s);
    CHECK(r.type == lorapkt::kTypeGateStatus && r.haveSaving && r.haveRace && r.raceSum == raceSum(301) &&
          r.utcMs == s.utcMs && !r.utcNtp);
    s.utcNtp = true;
    r = answer(st, poll(9, 0), s);
    CHECK(r.type == lorapkt::kTypeGateStatus && r.utcMs == s.utcMs && r.utcNtp && !r.resting && !r.olderKept);
    s.utcNtp = false;
    CHECK(raceSum(254) == 255 && raceSum(255) == 1);   // never 0
    s.utcMs = 0;
    s.session.changes = 310;
    r = answer(st, poll(9, 0), s);
    CHECK(r.haveRace && r.utcMs == 0);   // unknown

    // The session's header page.
    Poll get = poll(9, 0, 1, kCmdGetRace);
    get.argLen = 1;
    get.args[0] = kRaceHeader;
    r = answer(st, overAir(get), s);
    CHECK(r.type == lorapkt::kTypeGateRace && r.first == kRaceHeader && r.session == 7 &&
          r.raceState == racelogic::State::Running);
    CHECK(r.format == s.session.format && r.nextMs == 0 && r.roundCount == 5);
    // Rounds, three at a time, then the rest.
    get.args[0] = 0;
    r = answer(st, get, s);
    CHECK(r.type == lorapkt::kTypeGateRace && r.first == 0 && r.count == 3);
    CHECK(r.rounds[1].n == 11 && r.rounds[1].endBy == racelogic::EndBy::Time && r.rounds[1].laps == 4 &&
          r.rounds[1].holeshot && r.rounds[1].minLapDs == 35 && r.rounds[1].startMs == 200000 &&
          r.rounds[1].endMs == 260000 && !r.rounds[1].final);
    CHECK(!r.rounds[2].holeshot);
    get.args[0] = 3;
    r = answer(st, get, s);
    CHECK(r.count == 2 && r.rounds[1].n == 14 && r.rounds[1].final && r.rounds[1].endMs == 0);
    CHECK(st.reply(get, s, 1, buf, sizeof buf) <= kLongestReply);
    get.args[0] = 0;
    CHECK(st.reply(get, s, 1, buf, sizeof buf) <= kLongestReply);
    // A round the timer no longer holds: no race reply.
    get.args[0] = 5;
    CHECK(answer(st, get, s).type != lorapkt::kTypeGateRace);

    // The format as a command, and what it refuses.
    uint8_t args[kRaceFormatArgs];
    raceFormatArgs(s.session.format, args);
    Poll set = poll(9, 0, 2, kCmdRaceFormat);
    memcpy(set.args, args, sizeof args);
    set.argLen = sizeof args;
    racelogic::Format f;
    CHECK(raceFormatArgs(overAir(set), f) && f == s.session.format);
    set.args[1] = 0;   // no laps
    CHECK(!raceFormatArgs(set, f));
    set.args[1] = 3;
    set.args[0] = 0x10;   // an unknown flag
    CHECK(!raceFormatArgs(set, f));
    set.args[0] = 0;
    set.argLen = kRaceFormatArgs - 1;
    CHECK(!raceFormatArgs(set, f));

    // A race start, and a final's laps.
    Poll start = poll(9, 0, 3, kCmdRaceStart);
    start.args[0] = 0xB8, start.args[1] = 0x0B;   // 3000 ms
    start.argLen = 2;
    uint16_t delay = 0;
    CHECK(raceStartDelay(start, &delay) && delay == 3000 && raceStartFinalLaps(start) == 0);
    start.args[2] = 5;
    start.argLen = 3;
    CHECK(raceStartDelay(start, &delay) && raceStartFinalLaps(start) == 5);
    start.args[2] = 0;
    CHECK(!raceStartDelay(start, &delay));
    start.args[2] = 51;
    CHECK(!raceStartDelay(start, &delay));

    // Race replies that do not add up are refused.
    lorapkt::Packet pkt;
    pkt.type = lorapkt::kTypeGateRace;
    pkt.len = 8;
    pkt.body[6] = 0;   // rounds from 0
    pkt.body[7] = 1;   // says one, has none
    CHECK(!decodeReply(pkt, r));
    pkt.body[6] = kRaceHeader;
    CHECK(!decodeReply(pkt, r));
}

// Who borrows a timer, as its owner's base station hears it.
static void testLent() {
    uint8_t out[sx::kMaxPayload];
    lorapkt::Packet pkt;
    const struct { const char *name, *arrives; } names[] = {{"", ""}, {"Alex", "Alex"}, {"1234567890123456789012", "1234567890123456789012"},
        {"123456789012345678901234", "1234567890123456789012"}, {"123456789012345678901\xC3\xA5" "4", "123456789012345678901"}};
    for (const auto& c : names) {
        const uint8_t off = (uint8_t)(strlen(c.name) * 37);
        const size_t n = encodeLent(kDefaultNet, 77, kRaceRunning, c.name, off, 5, out, sizeof out);
        Reply r;
        CHECK(n && n <= kLongestReply && lorapkt::decode(out, n, pkt) && decodeReply(pkt, r));
        CHECK(r.type == lorapkt::kTypeGateLent && r.net == kDefaultNet && r.boot == 77 && r.race == kRaceRunning && !r.cmdAck);
        CHECK(!strcmp(r.lentTo, c.arrives) && r.lentMore && r.lentOff == off);
    }
    // From a timer before that.
    for (const char* name : {"", "Alex", "123456789012345678901234"}) {
        memcpy(pkt.body + 6, name, strlen(name));
        pkt.len = (uint8_t)(6 + strlen(name));
        Reply r;
        CHECK(decodeReply(pkt, r) && !strcmp(r.lentTo, name) && !r.lentMore);
    }
    Reply r;
    pkt.len = 6 + kLentName + 1;   // a longer name than there is
    CHECK(!decodeReply(pkt, r));
    pkt.len = 5;
    CHECK(!decodeReply(pkt, r));
    for (int k = 0; k <= (int)Refusal::Borrowed; ++k) CHECK(k == 0 || strlen(refusalText((Refusal)k)) > 4);
}

// The sets a timer hears besides its own (Reply::neighbours).
static void testNeighbours() {
    Station st(kDefaultNet, 7);
    State s;
    uint8_t air[sx::kMaxPayload];
    auto hears = [&](uint16_t net, uint32_t nowMs) {
        Poll p = poll(1, 0);
        p.net = net;
        st.overhear(air, encodePoll(p, 0, air, sizeof air), nowMs);
    };
    auto count = [&](uint32_t nowMs) {
        s.nowMs = nowMs;
        s.seatsOn ^= 1;   // news, so that the answer is a status
        const Reply r = answer(st, poll(0, 0), s);
        CHECK(r.type == lorapkt::kTypeGateStatus);
        return r.neighbours;
    };
    CHECK(count(1000) == 0);
    for (int i = 0; i < 5; ++i) hears(0x1111, 1000 + i);   // sets, not packets
    CHECK(count(1010) == 1);
    hears(0x2222, 11000);
    CHECK(count(11000) == 2);
    // Another set's timer counts as its base station does.
    Station other(0x2222, 9);
    Poll theirs = poll(0, 0);
    theirs.net = 0x2222;
    st.overhear(air, other.reply(theirs, State(), 0, air, sizeof air), 11001);
    CHECK(count(11001) == 2);
    CHECK(count(1004 + kNeighbourMs - 1) == 2 && count(1004 + kNeighbourMs) == 1);
    CHECK(count(11001 + kNeighbourMs) == 0);

    // No set's: a pairing's, the question for older timers, one cut short, noise.
    const uint32_t now = 100000;
    const uint8_t body[12] = {5, 1, 2, 3};
    for (unsigned type = lorapkt::kTypePairFind; type <= lorapkt::kTypePairCancel; ++type)
        st.overhear(air, lorapkt::encode((uint8_t)type, 0, body, sizeof body, air, sizeof air), now);
    Poll q;
    askOlder(q);
    st.overhear(air, encodePoll(q, 0, air, sizeof air), now);
    Poll p = poll(1, 0);
    p.net = 0x3333;
    const size_t n = encodePoll(p, 0, air, sizeof air);
    st.overhear(air, lorapkt::kHeader + 1, now);
    air[0] ^= 1;
    st.overhear(air, n, now);
    CHECK(count(now) == 0);

    // Seven at most, and the next takes the place of the one not heard for longest.
    for (unsigned i = 1; i <= 7; ++i) {
        hears((uint16_t)(0x100 * i), now + 1000 * i);
        CHECK(count(now + 1000 * i) == i);
    }
    hears(0x800, now + 8000), hears(0x900, now + 9000);
    CHECK(count(now + 9000) == 7);
    CHECK(count(now + 3000 + kNeighbourMs) == 6);   // 0x300 was the oldest left
    CHECK(count(now + 9000 + kNeighbourMs) == 0);
}

// The faster speed: said in the status, and asked for with a moment.
static void testNear() {
    Station st(77, 4242);
    State s;
    st.accept(poll(77, 0));
    s.goesNear = true;
    uint8_t air[sx::kMaxPayload];
    lorapkt::Packet pkt;
    Reply r;
    size_t n = st.reply(poll(77, 0), s, 1, air, sizeof air);
    CHECK(n && lorapkt::decode(air, n, pkt) && decodeReply(pkt, r) && r.goesNear && !r.givesModes && r.givesOlder && !r.haveBad);
    // The packets its radio could not read go along, with or without it.
    s.countsBad = true, s.badCrc = 200, s.badHeader = 255;
    for (bool goes : {true, false}) {
        Station other(77, 4242);
        other.accept(poll(77, 0));
        s.goesNear = goes;
        n = other.reply(poll(77, 0), s, 1, air, sizeof air);
        CHECK(n == kLongestReply && lorapkt::decode(air, n, pkt) && decodeReply(pkt, r));
        CHECK(r.goesNear == goes && r.haveBad && r.badCrc == 200 && r.badHeader == 255);
    }
    Poll p = poll(77, 4242, 0, kCmdNear), q;
    uint8_t args[kNearArgs];
    nearArgs(0xFEDCBA98, 2100, args);
    p.argLen = sizeof args;
    memcpy(p.args, args, sizeof args);
    n = encodePoll(p, 1, air, sizeof air);
    uint32_t from;
    uint16_t hold;
    CHECK(n && lorapkt::decode(air, n, pkt) && decodePoll(pkt, q) && nearArgs(q, &from, &hold) && from == 0xFEDCBA98 && hold == 2100);
    q.argLen = 5;
    CHECK(!nearArgs(q, &from, &hold));
    q.argLen = 6, q.cmd = kCmdTime;
    CHECK(!nearArgs(q, &from, &hold));
}

int main() {
    testRoundTrip();
    testPassesAckAndResend();
    testIdleAndStatus();
    testStatusBesidePasses();
    testOverflowDropsOldest();
    testCommandsOnce();
    testSlots();
    testPower();
    testHeard();
    testRefusalAndHealth();
    testStartOfOtherBoot();
    testPassesBeforeRace();
    testHeldTop();
    testKeptPassesAgain();
    testOlderPasses();
    testSavedLaps();
    testModes();
    testGps();
    testRefused();
    testRace();
    testLent();
    testNeighbours();
    testNear();
    printf("test_gate_link: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
