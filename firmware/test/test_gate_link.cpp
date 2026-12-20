// The gate link (src/gate_link.cpp): polls and replies through the LoRa
// header, pass delivery with acks and resends, command dedup, and what is
// refused.
#include <stdio.h>
#include <string.h>

#include <string>

#include "gate_link.h"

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

    // Statuses from older timers still decode: without the poll's SNR and
    // count, without the checksum, and without the levels.
    uint8_t buf[sx::kMaxPayload];
    size_t n = st.reply(q, state, 9, buf, sizeof buf);
    lorapkt::Packet pkt;
    CHECK(lorapkt::decode(buf, n, pkt));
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
    // The base has never heard this boot: oldest passes first, three a reply.
    Reply r = answer(st, poll(0, 0));
    CHECK(r.type == lorapkt::kTypeGatePasses && r.count == 3);
    CHECK(r.passes[0].id == 1 && r.passes[0].seat == 0 && r.passes[0].ms == 1000 && r.passes[0].peak == 900);
    CHECK(r.passes[1].id == 2 && r.passes[1].seat == 3);
    st.accept(poll(0, 2));   // an ack for another boot confirms nothing
    CHECK(st.waiting() == 4);
    // The reply was lost: the same ack brings the same passes again.
    st.accept(poll(42, 0));
    CHECK(answer(st, poll(42, 0)).passes[0].id == 1);
    st.accept(poll(42, 3));
    CHECK(st.waiting() == 1);
    r = answer(st, poll(42, 3));
    CHECK(r.count == 1 && r.passes[0].id == 4 && r.passes[0].seat == 7);
    st.accept(poll(42, 4));
    CHECK(st.waiting() == 0);
    CHECK(answer(st, poll(42, 4)).type == lorapkt::kTypeGateStatus);
    // An ack from before the passes held, or from the future, changes nothing.
    st.addPass(1, 4000, 800);
    st.accept(poll(42, 1));
    CHECK(st.waiting() == 1);
    st.accept(poll(42, 9));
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

// Passes go out without a poll once a base station is heard, each once,
// clear of the next poll, and not again in a reply.
static void testPush() {
    Station st(kDefaultNet, 8);
    st.addPass(2, 1000, 900);
    CHECK(st.pushBytes() == lorapkt::kHeader + 6 + 1 + 9);
    CHECK(!st.pushFits(0, 100));   // no base station heard yet
    st.polled(10000);
    CHECK(st.pushFits(10000, 100));
    st.polled(11000);              // polls a second apart
    CHECK(st.pushFits(11200, 100) && !st.pushFits(11850, 100) && st.pushFits(13100, 100));
    CHECK(!st.pushFits(11000 + kPushQuietMs + 1, 100));
    uint8_t buf[sx::kMaxPayload];
    size_t n = st.push(kRaceRunning, 3, buf, sizeof buf);
    lorapkt::Packet pkt;
    Reply r;
    CHECK(n > 0 && lorapkt::decode(buf, n, pkt) && decodeReply(pkt, r));
    CHECK(r.type == lorapkt::kTypeGatePush && r.race == kRaceRunning && r.count == 1 && r.passes[0].id == 1 &&
          r.passes[0].seat == 2 && r.passes[0].ms == 1000);
    CHECK(st.pushBytes() == 0 && st.push(0, 3, buf, sizeof buf) == 0 && st.waiting() == 1);
    // Four more: three in a push, the fourth in the next.
    for (int i = 0; i < 4; ++i) st.addPass(1, 2000 + i, 800);
    CHECK(st.pushBytes() == lorapkt::kHeader + 6 + 1 + 3 * 9);
    n = st.push(0, 4, buf, sizeof buf);
    CHECK(lorapkt::decode(buf, n, pkt) && decodeReply(pkt, r) && r.count == 3 && r.passes[0].id == 2 && r.passes[2].id == 4);
    // Pass 5 is sent in a reply before it is pushed: not pushed after.
    st.accept(poll(8, 3));
    Reply rep = answer(st, poll(8, 3));
    CHECK(rep.type == lorapkt::kTypeGatePasses && rep.count == 2 && rep.passes[1].id == 5);
    CHECK(st.pushBytes() == 0);
    st.addPass(3, 3000, 700);
    CHECK(st.pushBytes() == lorapkt::kHeader + 6 + 1 + 9);
}

static void testOverflowDropsOldest() {
    Station st(kDefaultNet, 1);
    for (unsigned i = 0; i < Station::kKept + 3; ++i) st.addPass(0, i, 0);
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
    CHECK(encodePoll(p, 0, buf, sizeof buf) == sx::kMaxPayload);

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

int main() {
    testRoundTrip();
    testPassesAckAndResend();
    testIdleAndStatus();
    testPush();
    testOverflowDropsOldest();
    testCommandsOnce();
    testSlots();
    testRefused();
    printf("test_gate_link: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
