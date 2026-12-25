// Paired sets on one frequency: the base station's link (common/base_link.cpp)
// and the timer's end (firmware/src/gate_link.cpp), both on sealed packets
// (firmware/src/seal.cpp), over a simulated air that everybody hears, sends
// into and collides in. Somebody else is there too, records all of it and
// sends it again, changed or not. Whatever happens: each command is carried
// out once or reported as not done, each pass arrives once, and nobody but
// the pair gets anything carried out.
#include <initializer_list>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "base_link.h"
#include "../../firmware/src/pairing.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;
static uint32_t rnd() {
    static uint32_t x = 88172645u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return x;
}
static void random(uint8_t* out, size_t n) {
    while (n--) *out++ = (uint8_t)(rnd() >> 13);
}
static seal::Pair newPair() {
    seal::Pair p;
    p.net = (uint16_t)rnd();
    random(p.key, sizeof p.key);
    return p;
}

struct Timer {
    uint16_t boot;
    std::unique_ptr<gate::Station> station;
    seal::Timer sealed{gate::kDefaultNet};
    const seal::Pair* pair;   // null: unpaired
    gate::State state;
    std::map<uint8_t, int> done;   // commands carried out, by the test's own number
    std::vector<uint8_t> starts;
    uint32_t deafUntil = 0;

    Timer(uint16_t b, const seal::Pair* p) : boot(b), pair(p) { start(0); }
    void start(uint32_t now) {
        station.reset(new gate::Station(gate::kDefaultNet, ++boot));
        if (pair) sealed.pair(*pair, random);
        state.slotsCurrent = true;
        deafUntil = now + 300;
    }
    Bytes hears(const Bytes& air, uint32_t now) {
        uint8_t plain[sx::kMaxPayload], out[sx::kMaxPayload], over[sx::kMaxPayload];
        size_t m = air.size();
        if (pair) {
            switch (sealed.open(air.data(), air.size(), plain, &m)) {
            case seal::Timer::Got::Answer: return Bytes(plain, plain + m);
            case seal::Timer::Got::Packet: break;
            default: return Bytes();
            }
        } else {
            memcpy(plain, air.data(), m);
        }
        lorapkt::Packet pkt;
        gate::Poll q;
        if (!lorapkt::decode(plain, m, pkt) || !gate::decodePoll(pkt, q) || q.net != station->net()) return Bytes();
        state.nowMs = now;
        if (station->accept(q)) {
            if (q.cmd == gate::kCmdSetSlot && q.argLen == 7) ++done[q.args[3]];
            if (q.cmd == gate::kCmdRaceStart) starts.push_back(q.args[0]);
            station->done(q);
        }
        size_t n = station->reply(q, state, 0, out, sizeof out);
        if (!pair) return Bytes(out, out + n);
        n = sealed.close(out, n, over, sizeof over);
        return Bytes(over, over + n);
    }
};

struct Set {
    base::Link link;
    Timer* timer;
    std::map<uint32_t, int> got;   // passes the base station holds, by their time
    uint32_t read = 0;
    explicit Set(Timer* t, const seal::Pair* p) : timer(t) {
        link.setRun(rnd() | 1);
        if (p) link.pair(*p, random);
    }
    bool command(uint8_t mark, uint32_t now) {   // a seat change that carries a mark in its threshold
        const uint8_t a[7] = {0, 1, 0x1A, mark, 0x84, 0x03, 255};
        return link.command(gate::kCmdSetSlot, a, sizeof a, now, true);
    }
    void collect() {
        while (read < link.passCount()) ++got[link.pass(++read)->ms];
    }
};

struct World {
    struct Packet {
        Bytes data;
        uint32_t from, to;
        int sender;   // set index: its base station's; 100 + index: its timer's; -1: somebody else's
        bool spoiled = false;
    };
    std::vector<std::unique_ptr<Set>> sets;
    std::vector<Packet> air;
    std::vector<Bytes> heard;   // by somebody who records everything
    uint32_t now = 1000;
    unsigned lossPct = 0;
    // What somebody else sends, every attackMs, once the air is free.
    unsigned attackMs = 0;
    uint32_t attackAt = 0;
    int kinds = 0;
    unsigned long attacks = 0;

    Set& add(Timer* t, const seal::Pair* p) {
        sets.emplace_back(new Set(t, p));
        return *sets.back();
    }
    void send(const Bytes& d, int sender, uint32_t after = 0) {
        if (d.empty()) return;
        Packet p{d, now + after, now + after + air::airtimeUs(air::kModulation, d.size()) / 1000 + 1, sender};
        for (Packet& o : air)
            if (o.to > p.from && o.from < p.to) o.spoiled = p.spoiled = true;
        if (sender >= 0) heard.push_back(d);
        air.push_back(p);
    }
    void attack() {
        if (!attackMs || now < attackAt || !air.empty() || heard.empty()) return;
        attackAt = now + attackMs / 2 + rnd() % attackMs;
        Bytes d = heard[rnd() % (rnd() % 2 ? heard.size() : heard.size() < 8 ? heard.size() : 8)];
        if (rnd() % 3 == 0) d = heard[heard.size() - 1 - rnd() % (heard.size() < 6 ? heard.size() : 6)];
        switch (rnd() % 5) {
        case 0: break;                                    // as it was
        case 1: d[rnd() % d.size()] ^= (uint8_t)(1u << rnd() % 8); break;
        case 2: if (d.size() > 5) d[3] = (uint8_t)rnd(), d[4] = (uint8_t)rnd(); break;   // another number
        case 3: random(d.data() + d.size() - 4, 4); break;
        default: {                                        // unsealed, as before pairing: a race start
            gate::Poll q;
            q.net = gate::kDefaultNet;
            q.cmd = gate::kCmdRaceStart;
            q.cmdSeq = (uint8_t)rnd();
            q.argLen = 2;
            q.args[0] = 0xEE;
            uint8_t out[sx::kMaxPayload];
            size_t n = gate::encodePoll(q, 0, out, sizeof out);
            d.assign(out, out + n);
        }
        }
        ++attacks;
        send(d, -1);
    }
    void step() {
        ++now;
        attack();
        for (size_t i = 0; i < air.size();) {
            if (now < air[i].to) {
                ++i;
                continue;
            }
            Packet p = air[i];
            air.erase(air.begin() + i);
            if (p.sender >= 0 && p.sender < 100) sets[p.sender]->link.sendDone(true, now);
            for (size_t k = 0; k < sets.size(); ++k) {
                Set& s = *sets[k];
                if (!p.spoiled && p.sender != (int)k && !(lossPct && rnd() % 100 < lossPct))
                    s.link.received(p.data.data(), p.data.size(), -70, 9, now);
                if (s.timer && p.sender != 100 + (int)k && !p.spoiled && now >= s.timer->deafUntil &&
                    !(lossPct && rnd() % 100 < lossPct))
                    send(s.timer->hears(p.data, now), 100 + (int)k, 8);
            }
        }
        for (size_t k = 0; k < sets.size(); ++k) {
            uint8_t out[sx::kMaxPayload];
            size_t n = sets[k]->link.poll(now, out, sizeof out);
            if (n) send(Bytes(out, out + n), (int)k);
            sets[k]->collect();
        }
    }
    void run(uint32_t ms) {
        for (uint32_t end = now + ms; now < end;) step();
    }
    bool linked(size_t k, uint32_t within = 20000) {
        for (uint32_t end = now + within; now < end && !sets[k]->link.boot();) step();
        return sets[k]->link.boot() == sets[k]->timer->boot;
    }
};

// Commands and passes over a poor link with somebody replaying: each once.
static void poorLink(unsigned loss, unsigned attackMs) {
    const seal::Pair p = newPair();
    Timer t(100, &p);
    World w;
    Set& s = w.add(&t, &p);
    w.lossPct = loss, w.attackMs = attackMs;
    CHECK(w.linked(0));
    std::map<uint32_t, int> sent;
    int refused = 0;   // too many wait already: the page is told
    for (uint8_t mark = 1; mark <= 60; ++mark) {
        refused += !s.command(mark, w.now);
        for (int k = 0; k < 3; ++k) {
            t.station->addPass((uint8_t)k, w.now + (uint32_t)k, 900);
            ++sent[w.now + (uint32_t)k];
        }
        w.run(1500 + rnd() % 1500);
    }
    w.lossPct = 0, w.attackMs = 0;
    w.run(20000);
    int missing = 0;
    for (uint8_t mark = 1; mark <= 60; ++mark) {
        CHECK(t.done[mark] <= 1);
        missing += !t.done[mark];
    }
    // The ones not carried out are the ones the page was told of.
    CHECK(missing <= (int)s.link.failedCommands() + refused && (loss || attackMs || !missing));
    CHECK(s.got == sent && !s.link.lostPasses());
    CHECK(t.starts.empty());
    printf("  %u %% lost, somebody every %u ms (%lu packets): %d of 60 commands not carried out, %lu told, %d refused, passes %zu of %zu\n",
           loss, attackMs, w.attacks, missing, (unsigned long)s.link.failedCommands(), refused, s.got.size(), sent.size());
}

static unsigned long number(Set& s, const char* key) {
    static char out[16384];
    size_t len;
    s.link.api("GET", "/api/state", "since=99999", 0, out, sizeof out, &len);
    const std::string k = std::string("\"") + key + "\":";
    const char* at = strstr(out, k.c_str());
    CHECK(at);
    return at ? strtoul(at + k.size(), nullptr, 10) : 0;
}

// Two pairs in range of each other on one channel, or a pair beside an
// unpaired set, which takes no turns: nothing reaches the wrong one, and two
// pairs both get through.
static void twoSets(bool otherPaired, bool busy) {
    const seal::Pair p = newPair(), q = newPair();
    Timer mine(200, &p), theirs(300, otherPaired ? &q : nullptr);
    World w;
    Set& a = w.add(&mine, &p);
    Set& b = w.add(&theirs, otherPaired ? &q : nullptr);
    // Two pairs that start within the same 0.1 s get in each other's way for
    // 10 s on average, 45 at most (of 1,500 simulated); a second apart, not at all.
    w.linked(0, 60000), w.linked(1, 60000);
    CHECK(!otherPaired || (a.link.boot() == mine.boot && b.link.boot() == theirs.boot));
    mine.state.race = theirs.state.race = busy ? gate::kRaceRunning : gate::kRaceStopped;   // polled without a pause
    w.run(5000);   // the session is read
    const uint32_t from = w.now;
    unsigned long worst = 0, before[2] = {number(a, "replies"), number(b, "replies")};
    for (uint8_t i = 1; i <= 20; ++i) {
        if (!busy) w.run(70000);   // the pace is slow again
        CHECK(a.command(i, w.now) && b.command((uint8_t)(100 + i), w.now));
        mine.station->addPass(0, 1000u + i, 900), theirs.station->addPass(0, 5000u + i, 900);
        const uint32_t added = w.now;
        while (w.now - added < 6000) {
            w.step();
            const bool both = a.got.count(1000u + i) && b.got.count(5000u + i);
            if (!both && w.now - added > worst) worst = w.now - added;
        }
    }
    const unsigned long ms = w.now - from, n[2] = {number(a, "replies") - before[0], number(b, "replies") - before[1]};
    w.run(20000);
    for (auto& d : mine.done) CHECK(d.first <= 20 && d.second == 1);
    for (auto& d : theirs.done) CHECK(d.first > 100 && d.second == 1);
    for (auto& g : a.got) CHECK(g.first <= 1020 && g.second == 1);
    for (auto& g : b.got) CHECK(g.first >= 5001 && g.second == 1);
    CHECK(mine.done.size() == 20 && theirs.done.size() == 20 && a.got.size() == 20 && b.got.size() == 20);
    printf("  beside a set that is %s, %s: carried out %zu and %zu of 20, both passes within %lu ms, an answer every %lu and %lu ms\n",
           otherPaired ? "paired" : "not paired", busy ? "both in a race" : "both idle", mine.done.size(), theirs.done.size(),
           worst, ms / (n[0] + 1), ms / (n[1] + 1));
}

// Either end starts again: found within seconds, nothing carried out twice.
static void restarts() {
    const seal::Pair p = newPair();
    Timer t(400, &p);
    World w;
    Set* s = &w.add(&t, &p);
    CHECK(w.linked(0));
    CHECK(s->command(1, w.now));
    w.run(3000);
    CHECK(t.done[1] == 1);
    uint32_t worst = 0;
    for (int i = 0; i < 20; ++i) {
        w.run(rnd() % 3000);
        t.start(w.now);
        const uint32_t from = w.now;
        while (s->link.boot() != t.boot && w.now - from < 20000) w.step();
        CHECK(s->link.boot() == t.boot);
        if (w.now - from > worst) worst = w.now - from;
    }
    uint32_t worstBase = 0;
    for (int i = 0; i < 20; ++i) {
        w.run(rnd() % 3000);
        w.sets.clear();
        w.air.clear();
        s = &w.add(&t, &p);
        const uint32_t from = w.now;
        CHECK(w.linked(0));
        if (w.now - from > worstBase) worstBase = w.now - from;
        const uint8_t mark = (uint8_t)(50 + i);
        CHECK(s->command(mark, w.now));
        w.run(5000);
        CHECK(t.done[mark] == 1);
    }
    printf("  found again within %lu ms of the timer's start, %lu of the base station's\n", (unsigned long)worst,
           (unsigned long)worstBase);
}

// The timer starts again with a command under way: carried out once, or not
// at all and said so.
static void commandAcrossStart() {
    int not_ = 0;
    for (int i = 0; i < 200; ++i) {
        const seal::Pair p = newPair();
        Timer t(600, &p);
        World w;
        Set& s = w.add(&t, &p);
        w.lossPct = i % 2 * 10;
        CHECK(w.linked(0, 60000));
        if (i % 4 > 1) t.state.race = gate::kRaceRunning;
        w.run(4000 + rnd() % 2500);
        const unsigned failed = s.link.failedCommands();
        t.start(w.now);
        t.deafUntil = w.now + 1500;
        w.run(rnd() % 2000);
        s.command(1, w.now);
        w.run(20000);
        CHECK(t.done[1] <= 1 && (t.done[1] == 1 || s.link.failedCommands() == failed + 1));
        not_ += !t.done[1];
    }
    printf("  a start of the timer with a command under way: %d of 200 not carried out, and said so\n", not_);
}

// Paired with another timer: nothing waiting for the one before reaches it,
// and what somebody else had of its passes is not called lost.
static void anotherTimer() {
    const seal::Pair p = newPair();
    Timer old(700, nullptr), mine(900, &p);
    World w;
    Set& s = w.add(&old, nullptr);
    CHECK(w.linked(0));
    w.run(3000);
    for (uint32_t i = 1; i <= 3; ++i) mine.station->addPass(0, 1000 * i, 900);
    gate::Poll taken;   // by another base station
    taken.net = gate::kDefaultNet, taken.boot = mine.boot, taken.ack = 3;
    mine.station->accept(taken);
    mine.station->addPass(0, 4000, 900);
    old.deafUntil = ~0u;
    s.command(9, w.now);
    s.timer = &mine;
    s.link.pair(p, random);
    CHECK(s.link.failedCommands() == 1 && !s.link.boot());
    w.run(9000);
    CHECK(s.link.boot() == mine.boot && mine.done.empty() && !s.link.lostPasses() && s.got.count(4000));
}

// Another base station had the timer meanwhile, without a restart of it:
// its command number stands where this one's would go on.
static void numberMovedOn() {
    const seal::Pair p = newPair();
    Timer t(500, &p);
    World w;
    Set& s = w.add(&t, &p);
    CHECK(w.linked(0));
    s.command(1, w.now);
    w.run(4000);
    CHECK(t.done[1] == 1);
    for (int used = 1; used < 12; ++used) {   // the other one's commands
        gate::Poll q;
        q.net = gate::kDefaultNet;
        q.boot = t.boot;
        q.cmd = gate::kCmdRaceStart;
        lorapkt::Packet pkt;
        uint8_t out[sx::kMaxPayload];
        // the timer confirms the number the base station would use next
        w.run(300);
        for (int k = 0; k < used; ++k) {
            q.cmdSeq = (uint8_t)(rnd() | 1);
            size_t n = gate::encodePoll(q, 0, out, sizeof out);
            CHECK(lorapkt::decode(out, n, pkt) && gate::decodePoll(pkt, q));
            if (t.station->accept(q)) t.station->done(q);
        }
        s.link.pair(p, random);   // a new session
        const uint8_t mark = (uint8_t)(10 + used);
        CHECK(s.command(mark, w.now));
        w.run(5000);
        CHECK(t.done[mark] == 1);
    }
    CHECK(!s.link.failedCommands());
}

// Another base station's search, heard while the link is idle: this one keeps
// quiet while timers answer it, but not in a round, nor with a command to send.
static void besideASearch() {
    const seal::Pair p = newPair();
    Timer t(600, &p);
    World w;
    Set& s = w.add(&t, &p);
    CHECK(w.linked(0));
    enum Does { Nothing, Races, Commands };
    for (Does does : {Nothing, Races, Commands, Nothing}) {
        t.state.race = does == Races ? gate::kRaceRunning : gate::kRaceStopped;
        w.run(does == Races ? 5000 : 62000);
        auto idle = [&] { return w.air.empty() && !s.link.awaiting(); };
        while (!idle()) w.step();
        const uint8_t body[1] = {pairing::kAnswers};
        uint8_t find[sx::kMaxPayload];
        s.link.received(find, lorapkt::encode(lorapkt::kTypePairFind, 0, body, sizeof body, find, sizeof find), -60, 9, w.now);
        if (does == Commands) s.command(77, w.now);
        const uint32_t heard = w.now;
        while (!s.link.awaiting() && w.now - heard < 5000) w.step();
        if (does == Nothing) CHECK(w.now - heard >= pairing::kAnswers * pairing::kAnswerMs);
        else CHECK(w.now - heard < 500);
        w.run(2000);
        CHECK(s.link.linkUp(w.now));
    }
    CHECK(t.done[77] == 1);
}

int main() {
    poorLink(0, 0);
    poorLink(0, 400);
    poorLink(10, 700);
    poorLink(25, 0);
    for (bool busy : {false, true}) twoSets(true, busy), twoSets(false, busy);
    restarts();
    commandAcrossStart();
    anotherTimer();
    numberMovedOn();
    besideASearch();
    printf("test_paired_link: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
