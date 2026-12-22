// Pairing (src/pairing.cpp): both ends over a pretend channel that loses
// packets, with starts at any moment, several timers, and somebody in
// between who answers each end as the other.
#include <stdio.h>
#include <string.h>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include "lora_air.h"
#include "pairing.h"
#include "third_party/monocypher/monocypher-ed25519.h"

using pairing::Base;
using pairing::No;
using pairing::Timer;

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint32_t rnd() {
    static uint32_t x = 2463534242u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return x;
}
static void random(uint8_t* out, size_t n) {
    while (n--) *out++ = (uint8_t)(rnd() >> 11);
}
using Bytes = std::vector<uint8_t>;
static bool samePair(const seal::Pair& a, const seal::Pair& b) { return a.net == b.net && !memcmp(a.key, b.key, sizeof a.key); }

struct Gate {   // a timer with its storage
    uint32_t id;
    std::unique_ptr<Timer> end;
    bool have = false, storeFails = false, open = false;
    seal::Pair kept;
    uint8_t channel = 0xFF;
    No no = No::None;
    int rows = 0, abandoned = 0, stores = 0;
    float rssi = -50;
    explicit Gate(uint32_t i) : id(i) { start(); }
    void start() { end.reset(new Timer(id, random)); }
    void hears(const Bytes& d, uint32_t now) {
        lorapkt::Packet p;
        if (!lorapkt::decode(d.data(), d.size(), p)) return;
        No why = no != No::None ? no : have && !open ? No::Paired : No::None;
        switch (end->hear(p, have ? &kept : nullptr, why, now)) {
        case Timer::Event::Row: ++rows; break;
        case Timer::Event::Abandoned: ++abandoned; break;
        case Timer::Event::Store:
            if (!storeFails) kept = end->pair(), channel = end->channel(), have = true, open = false, ++stores;
            end->stored(!storeFails, now);
            break;
        case Timer::Event::None: break;
        }
    }
};

struct World {
    struct Packet {
        Bytes data;
        uint32_t from, to;
        int sender;   // -1 the base station, else the gate
        bool spoiled = false;
    };
    std::unique_ptr<Base> base{new Base(random)};
    std::vector<Gate*> gates;
    std::vector<Packet> air;
    uint32_t now = 1000;
    unsigned lossPct = 0;
    // Somebody in between: gets each packet before the other end, and says
    // what that end hears instead (nothing if empty).
    std::function<Bytes(const Bytes&, int sender)> between;
    std::vector<Bytes> said;
    void send(const uint8_t* d, size_t n, int sender) {
        Packet p{Bytes(d, d + n), now, now + air::airtimeUs(air::kModulation, n) / 1000 + 1, sender};
        CHECK(n <= 70);
        for (Packet& o : air)
            if (o.to > p.from) o.spoiled = p.spoiled = true;
        said.push_back(p.data);
        air.push_back(p);
    }
    void step() {
        ++now;
        for (size_t i = 0; i < air.size();) {
            if (now < air[i].to) {
                ++i;
                continue;
            }
            Packet p = air[i];
            air.erase(air.begin() + i);
            if (p.sender < 0) base->sendDone(now);
            if (p.spoiled || rnd() % 100 < lossPct) continue;
            Bytes d = between ? between(p.data, p.sender) : p.data;
            if (d.empty()) continue;
            if (p.sender < 0) {
                for (Gate* g : gates) g->hears(d, now);
            } else {
                lorapkt::Packet pkt;
                if (lorapkt::decode(d.data(), d.size(), pkt)) base->received(pkt, gates[p.sender]->rssi, now);
            }
        }
        uint8_t out[sx::kMaxPayload];
        if (size_t n = base->poll(now, out, sizeof out)) send(out, n, -1);
        for (size_t i = 0; i < gates.size(); ++i) {
            Timer::Event e;
            size_t n = gates[i]->end->send(now, out, sizeof out, &e);
            gates[i]->abandoned += e == Timer::Event::Abandoned;
            if (n) send(out, n, (int)i);
        }
    }
    void run(uint32_t ms) {
        for (uint32_t end = now + ms; now < end;) step();
    }
    bool until(Base::State s, uint32_t ms) {
        for (uint32_t end = now + ms; now < end && base->state() != s;) step();
        return base->state() == s;
    }
};

static void rows() {
    std::set<unsigned> seen;
    for (unsigned n = 0; n < pairing::kRows; ++n) {
        pairing::Row r = pairing::row(n);
        unsigned code = 0;
        bool red = false, green = false;
        for (auto c : r.at) {
            CHECK((unsigned)c < 4);
            code = code * 4 + (unsigned)c;
            red |= c == pairing::Colour::Red, green |= c == pairing::Colour::Green;
        }
        CHECK(!(red && green));
        seen.insert(code);
    }
    CHECK(seen.size() == pairing::kRows);
}

// Search, exchange, Add: both ends hold the same.
static void pairs(unsigned loss, int times) {
    std::map<unsigned, int> spread;
    std::set<uint16_t> nets;
    uint32_t worstRow = 0, worstAdd = 0;
    int shown = 0;
    for (int i = 0; i < times; ++i) {
        Gate g(0x10000000u + (uint32_t)i);
        World w;
        w.gates = {&g};
        w.lossPct = loss;
        w.base->find(w.now);
        while (!w.base->found() && w.now < 60000) w.step();
        CHECK(w.base->found() == 1 && w.base->at(0).id == g.id && w.base->at(0).no == No::None);
        uint32_t from = w.now;
        w.base->start(g.id, w.now);
        if (!w.until(Base::State::Row, 30000)) {
            CHECK(loss && w.base->state() == Base::State::Failed && w.base->why() == Base::Why::Silent);
            continue;
        }
        ++shown;
        if (w.now - from > worstRow) worstRow = w.now - from;
        CHECK(g.rows == 1 && !g.have && g.end->row() == w.base->row() && samePair(g.end->pair(), w.base->pair()));
        CHECK(w.base->rowLeftMs(w.now) == pairing::kRowMs);
        w.run(5000);
        from = w.now;
        w.base->add(w.base->pair(), g.id, 2, w.now);
        CHECK(w.until(Base::State::Added, 60000));
        if (w.now - from > worstAdd) worstAdd = w.now - from;
        CHECK(g.have && g.channel == 2 && g.stores == 1 && samePair(g.kept, w.base->pair()) && !g.end->busy());
        CHECK(!g.abandoned);
        unsigned code = 0;
        for (auto c : w.base->row().at) code = code * 4 + (unsigned)c;
        ++spread[code];
        nets.insert(g.kept.net);
        // Nothing secret was said.
        for (const Bytes& d : w.said)
            for (size_t k = 0; k + 8 <= d.size(); ++k) CHECK(memcmp(&d[k], g.kept.key, 8) && memcmp(&d[k], g.kept.key + 24, 8));
    }
    CHECK(shown >= times * (loss ? 9 : 10) / 10 && (int)nets.size() > shown * 9 / 10);
    printf("  %u %% lost: %d of %d reached the row, within %lu ms; added within %lu ms; %zu different rows\n", loss, shown, times,
           (unsigned long)worstRow, (unsigned long)worstAdd, spread.size());
}

// Every timer in range is found, the paired ones are not, the strongest is first.
static void finds() {
    int worst = 0;
    for (int round = 0; round < 40; ++round) {
        std::vector<std::unique_ptr<Gate>> own;
        World w;
        for (uint32_t i = 0; i < 8; ++i) {
            own.emplace_back(new Gate(100 + i));
            own[i]->rssi = -90 + (float)(rnd() % 60);
            w.gates.push_back(own[i].get());
        }
        own[3]->have = true;
        own[5]->no = No::Round;
        w.lossPct = 10;
        w.base->find(w.now);
        const uint32_t from = w.now;
        while (w.base->found() < 7 && w.now - from < 60000) w.step();
        CHECK(w.base->found() == 7);
        if ((int)(w.now - from) > worst) worst = (int)(w.now - from);
        w.run(3000);
        CHECK(w.base->found() == 7);
        for (unsigned i = 0; i < 7; ++i) {
            const pairing::Found& f = w.base->at(i);
            CHECK(f.id != 103 && f.rssi == own[f.id - 100]->rssi && (f.no == No::Round) == (f.id == 105));
            CHECK(!i || w.base->at(i - 1).rssi >= f.rssi);
        }
    }
    printf("  7 timers found within %d ms\n", worst);
}

// Somebody in between: a key of their own to each end. The rows agree by
// chance only, and Add under another key is not taken.
static void inBetween() {
    int alike = 0, shown = 0;
    const int kTimes = 1500;
    for (int i = 0; i < kTimes; ++i) {
        Gate real(7);
        World w;
        w.gates = {&real};
        // A timer to the base station, a base station to the timer.
        Gate falseGate(7);
        Base falseBase(random);
        falseBase.start(7, w.now);
        Bytes toBase;
        w.between = [&](const Bytes& d, int sender) -> Bytes {
            uint8_t out[sx::kMaxPayload];
            Timer::Event e;
            size_t n;
            lorapkt::Packet p;
            if (sender < 0) {
                falseGate.hears(d, w.now);
                n = falseGate.end->send(w.now + 8, out, sizeof out, &e);
                toBase.assign(out, out + n);
                falseBase.sendDone(w.now - 2000);
                n = falseBase.poll(w.now, out, sizeof out);
                return Bytes(out, out + n);
            }
            CHECK(lorapkt::decode(d.data(), d.size(), p));
            falseBase.received(p, 0, w.now);
            return toBase;
        };
        w.base->start(7, w.now);
        if (!w.until(Base::State::Row, 14000) || !real.rows) continue;
        ++shown;
        alike += w.base->row() == real.end->row();
        CHECK(!samePair(w.base->pair(), real.end->pair()));
        if (w.base->row() == real.end->row() || i % 10) continue;
        w.between = nullptr;
        w.base->add(w.base->pair(), 7, 1, w.now);   // the person pressed Add without looking
        w.run(10000);
        CHECK(!real.have && w.base->state() == Base::State::Adding);
    }
    CHECK(shown > kTimes * 9 / 10 && alike < 3 * shown / (int)pairing::kRows + 5);
    printf("  somebody in between: %d of %d rows alike, 1 in %u expected\n", alike, shown, pairing::kRows);
}

static Bytes make(uint8_t type, uint32_t id, const Bytes& rest) {
    Bytes b = {(uint8_t)id, (uint8_t)(id >> 8), (uint8_t)(id >> 16), (uint8_t)(id >> 24)};
    b.insert(b.end(), rest.begin(), rest.end());
    uint8_t out[sx::kMaxPayload];
    size_t n = lorapkt::encode(type, 0, b.data(), b.size(), out, sizeof out);
    return Bytes(out, out + n);
}
static Bytes some(size_t n) {
    Bytes b(n);
    random(b.data(), n);
    return b;
}

// New exchanges as fast as somebody can ask: one in kEveryMs, and each one
// given up is shown.
static void hurried() {
    Gate g(9);
    uint8_t out[sx::kMaxPayload];
    Timer::Event e;
    int keys = 0;
    std::set<Bytes> different;
    for (uint32_t now = 1000; now < 601000; now += 100) {
        g.hears(make(lorapkt::kTypePairStart, 9, some(32)), now);
        size_t n = g.end->send(now + 8, out, sizeof out, &e);
        g.abandoned += e == Timer::Event::Abandoned;
        if (n) ++keys, different.insert(Bytes(out, out + n));
    }
    CHECK(keys == 60 && different.size() == 60 && g.abandoned == 60 && !g.rows);
    // A key that is not the one of the hash; a key that makes the secret known.
    uint8_t zero[32] = {}, hash[64];
    crypto_sha512_ctx ctx;
    crypto_sha512_init(&ctx);
    crypto_sha512_update(&ctx, zero, sizeof zero);
    crypto_sha512_final(&ctx, hash);
    g.hears(make(lorapkt::kTypePairStart, 9, Bytes(hash, hash + 32)), 700000);
    g.hears(make(lorapkt::kTypePairOpen, 9, some(32)), 700100);
    g.hears(make(lorapkt::kTypePairOpen, 9, Bytes(32, 0)), 700200);
    CHECK(!g.rows && g.end->busy());
    g.hears(make(lorapkt::kTypePairAdd, 9, some(9)), 700300);
    CHECK(!g.have);
}

// Not now: said, and the page's Add stays pending until it can be done.
static void refused() {
    Gate g(11);
    World w;
    w.gates = {&g};
    g.no = No::Trial;
    w.base->start(11, w.now);
    CHECK(w.until(Base::State::Failed, 3000) && w.base->why() == Base::Why::Refused && w.base->refusal() == No::Trial);
    g.no = No::None;
    w.base->start(11, w.now);
    CHECK(w.until(Base::State::Row, 3000));
    g.no = No::Round;
    w.base->add(w.base->pair(), 11, 3, w.now);
    w.run(4000);
    CHECK(!g.have && w.base->state() == Base::State::Adding && w.base->refusal() == No::Round);
    g.no = No::None, g.storeFails = true;
    w.run(4000);
    CHECK(!g.have && w.base->state() == Base::State::Adding && w.base->refusal() == No::Storage);
    g.storeFails = false;
    CHECK(w.until(Base::State::Added, 10000) && g.have && g.channel == 3);
    // Nobody presses anything: the page's row ends first, then the timer's.
    Gate h(12);
    w.gates = {&h};
    w.base->start(12, w.now);
    CHECK(w.until(Base::State::Row, 3000));
    CHECK(w.until(Base::State::Failed, pairing::kRowMs + 10) && w.base->why() == Base::Why::Late && h.end->busy());
    w.run(pairing::kAddMs);
    CHECK(!h.end->busy() && !h.have);
}

// Either end starts again while the pair is added: both end up with it, or neither.
static void restarts() {
    int neither = 0;
    for (int i = 0; i < 300; ++i) {
        Gate g(13);
        World w;
        w.gates = {&g};
        w.lossPct = 30;
        w.base->start(13, w.now);
        if (!w.until(Base::State::Row, 15000)) continue;
        const seal::Pair pending = w.base->pair();   // stored by the base station first
        w.base->add(pending, 13, 1, w.now);
        w.run(rnd() % 1500);
        if (i % 2) g.start();
        if (i % 3) w.base.reset(new Base(random)), w.base->add(pending, 13, 1, w.now);
        const bool done = w.until(Base::State::Added, 30000);
        CHECK(done == g.have && g.stores <= 1);
        if (g.have) CHECK(samePair(g.kept, pending) && g.channel == 1);
        else ++neither;   // the timer started again before it had stored: to be paired anew
    }
    CHECK(neither < 200);
    // A timer that is paired is no other's, until its owner opens it.
    Gate g(14);
    World w;
    w.gates = {&g};
    w.base->start(14, w.now);
    CHECK(w.until(Base::State::Row, 3000));
    w.base->add(w.base->pair(), 14, 1, w.now);
    CHECK(w.until(Base::State::Added, 3000));
    const seal::Pair first = g.kept;
    Base other(random);
    w.base.reset(new Base(random));
    w.run(pairing::kEveryMs);
    w.base->start(14, w.now);
    CHECK(w.until(Base::State::Failed, 3000) && w.base->refusal() == No::Paired);
    g.open = true;
    w.base->start(14, w.now);
    CHECK(w.until(Base::State::Row, 3000) && samePair(g.kept, first));   // the old one goes with Add only
    w.base->add(w.base->pair(), 14, 0, w.now);
    CHECK(w.until(Base::State::Added, 3000) && !samePair(g.kept, first) && g.channel == 0);
}

// Anything at all heard, at any step.
static void junk() {
    Gate g(15);
    Base b(random);
    uint8_t out[sx::kMaxPayload];
    for (uint32_t i = 0; i < 200000; ++i) {
        const uint32_t now = i * 37;
        Bytes d = make((uint8_t)(lorapkt::kTypePairFind + rnd() % 9), rnd() % 4 ? 15 : rnd(), some(rnd() % 60));
        g.hears(d, now);
        if (i % 5000 == 0) b.start(15, now);
        if (i % 7000 == 0) b.find(now);
        lorapkt::Packet p;
        if (lorapkt::decode(d.data(), d.size(), p)) b.received(p, 0, now);
        Timer::Event e;
        g.end->send(now, out, sizeof out, &e);
        b.poll(now, out, sizeof out);
        CHECK(!g.have && b.state() != Base::State::Row && b.state() != Base::State::Added);
    }
}

int main() {
    rows();
    pairs(0, 300);
    pairs(10, 200);
    pairs(30, 200);
    finds();
    inBetween();
    hurried();
    refused();
    restarts();
    junk();
    printf("test_pairing: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
