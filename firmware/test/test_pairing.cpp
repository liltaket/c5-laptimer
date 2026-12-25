// Pairing (src/pairing.cpp): both ends over a pretend channel that loses
// packets, with starts at any moment, several timers, and somebody in
// between who answers each end as the other.
#include <stdio.h>
#include <string.h>

#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <vector>

#include "gate_link.h"
#include "lora_air.h"
#include "pairing.h"
#include "third_party/monocypher/monocypher-ed25519.h"

using pairing::Base;
using pairing::No;
using pairing::Timer;

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// Two timers that draw after each other must not get numbers that go together:
// they would answer a search at the same moment again and again.
static uint32_t rnd() {
    static std::mt19937 g(2463534242u);
    return g();
}
static void random(uint8_t* out, size_t n) {
    while (n--) *out++ = (uint8_t)(rnd() >> 11);
}
using Bytes = std::vector<uint8_t>;
static bool samePair(const seal::Pair& a, const seal::Pair& b) { return a.net == b.net && !memcmp(a.key, b.key, sizeof a.key); }

struct Gate {   // a timer with its storage
    uint32_t id;
    std::unique_ptr<Timer> end;
    bool have = false, storeFails = false;
    const char* owner = "";
    seal::Pair kept;
    uint8_t channel = 0xFF;
    No no = No::None;
    bool guest = false;       // it has an owner who is away: whoever comes is a guest
    int rows = 0, abandoned = 0, stores = 0;
    float rssi = -50;
    explicit Gate(uint32_t i) : id(i) { start(); }
    void start() { end.reset(new Timer(id, random)); }
    void hears(const Bytes& d, uint32_t now) {
        lorapkt::Packet p;
        if (!lorapkt::decode(d.data(), d.size(), p)) return;
        Timer::Asked asked;
        if (have) asked.kept = &kept, asked.keptChannel = channel;
        asked.owned = have || guest;
        asked.owner = owner;
        asked.no = no != No::None ? no : have ? No::Paired : No::None;
        switch (end->hear(p, asked, now)) {
        case Timer::Event::Row: ++rows; break;
        case Timer::Event::Abandoned: ++abandoned; break;
        case Timer::Event::Store:
            if (!storeFails) kept = end->pair(), channel = end->channel(), have = true, ++stores;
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
    uint32_t now = 20000;   // the timer's own start counts as an exchange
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
        pairing::Row r = pairing::row((uint8_t)n);
        unsigned code = 0;
        for (auto c : r.at) {
            CHECK((unsigned)c < 4);
            code = code * 4 + (unsigned)c;
        }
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
        while (!w.base->found() && w.now < 80000) w.step();
        CHECK(w.base->found() == 1 && w.base->at(0).id == g.id && w.base->at(0).no == No::None);
        uint32_t from = w.now;
        w.base->start(g.id, 0, w.now);
        if (!w.until(Base::State::Row, 30000)) {
            CHECK(loss && w.base->state() == Base::State::Failed && w.base->why() == Base::Why::Silent);
            continue;
        }
        ++shown;
        if (w.now - from > worstRow) worstRow = w.now - from;
        CHECK(g.rows == 1 && !g.have && g.end->row() == w.base->row() && samePair(g.end->pair(), w.base->pair()));
        // Both ends count from the moment the timer shows its row. After a lost
        // answer the base station begins later.
        const int32_t late = (int32_t)(w.base->rowLeftMs(w.now) - g.end->rowLeftMs(w.now));
        CHECK(w.base->rowLeftMs(w.now) + w.base->rowAgeMs(w.now) == pairing::kRowMs && g.end->rowLeftMs(w.now) <= pairing::kRowMs);
        CHECK(loss ? late >= -5 : late >= -5 && late <= 5);
        w.run(i % 2 ? pairing::kRowMs - 1000 : 5000);
        from = w.now;
        CHECK(w.base->add(2, w.now));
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

// The timers in range are found, the strongest first, with who owns them. The
// search ends by itself and keeps them.
static void finds(unsigned count) {
    int worst = 0, whole = 0;
    constexpr int kTimes = 100;
    for (int round = 0; round < kTimes; ++round) {
        std::vector<std::unique_ptr<Gate>> own;
        World w;
        for (uint32_t i = 0; i < count; ++i) {
            own.emplace_back(new Gate((i * 3 + 3) % 8 + 100));
            own[i]->rssi = -90 + (float)(rnd() % 60);
            w.gates.push_back(own[i].get());
        }
        std::map<uint32_t, Gate*> by;
        for (auto& g : own) by[g->id] = g.get();
        by[103]->have = true;
        by[103]->owner = round % 2 ? "Kim" : "abcdefghijklmnopqrstuvwx";
        if (count > 1) by[106]->no = No::Round;
        w.lossPct = 10;
        w.base->find(w.now);
        const uint32_t from = w.now;
        while (w.base->found() < count && w.base->state() == Base::State::Finding) w.step();
        const unsigned found = w.base->found();
        if (found == count && (int)(w.now - from) > worst) worst = (int)(w.now - from);
        whole += found == count;
        CHECK(w.until(Base::State::Idle, pairing::kFindMs + pairing::kFindOlderMs) && w.base->found() == found);
        for (unsigned i = 0; i < found; ++i) {
            const pairing::Found& f = w.base->at(i);
            CHECK(by.count(f.id));
            if (!by.count(f.id)) continue;
            CHECK(f.rssi == by[f.id]->rssi && (f.no == No::Round) == (f.id == 106) && (f.no == No::Paired) == (f.id == 103) && f.owned == (f.id == 103));
            CHECK(f.guests && !f.use.guest && f.use.flewS == pairing::kNotFlown && !strcmp(f.owner, !*by[f.id]->owner ? "" : round % 2 ? "Kim" : "abcdefghijklmnopqrst"));   // a long name cut
            CHECK(!i || w.base->at(i - 1).rssi >= f.rssi);
        }
    }
    CHECK(whole >= (count > 3 ? kTimes * 9 / 10 : kTimes));
    printf("  %u timers: all found in %d of %d searches, within %d ms\n", count, whole, kTimes, worst);
}

// The question for older timers, after a search: on everybody's channel only,
// until two have answered, and what comes next is not held to that channel.
static void asksAfter() {
    const auto asks = [](World& w) {   // the next one, or none before the search ends
        for (;;) {
            const size_t said = w.said.size();
            w.step();
            if (w.base->state() != Base::State::Finding) return false;
            lorapkt::Packet p;
            gate::Poll q;
            if (w.said.size() > said && lorapkt::decode(w.said.back().data(), w.said.back().size(), p) && gate::decodePoll(p, q)) return gate::asksOlder(q);
        }
    };
    for (unsigned answers = 0; answers <= 2; ++answers) {
        World w;
        w.base->find(w.now);
        const uint32_t from = w.now;
        unsigned asked = 0;
        std::set<uint32_t> apart;   // by chance, or somebody's polls meet them all
        uint32_t last = 0;
        while (asks(w)) {
            if (last) apart.insert(w.now - last);
            last = w.now;
            CHECK(w.now - from >= pairing::kFindMs && w.base->channel(w.now) == 0);
            if (++asked > answers) continue;
            w.run(200);
            const uint8_t body[23] = {(uint8_t)gate::kDefaultNet, (uint8_t)(gate::kDefaultNet >> 8)};
            uint8_t out[sx::kMaxPayload];
            lorapkt::Packet p;
            CHECK(lorapkt::decode(out, lorapkt::encode(lorapkt::kTypeGateSlots, 0, body, sizeof body, out, sizeof out), p));
            w.base->received(p, -60, w.now);
        }
        CHECK(asked == (answers < 2 ? 6 : 2) && w.base->older() == (answers == 2) && (answers || apart.size() > 3));
        CHECK(w.base->state() == Base::State::Idle && w.now - from <= pairing::kFindMs + pairing::kFindOlderMs);
    }
    Gate g(7);
    World w;
    w.gates = {&g};
    w.base->find(w.now);
    CHECK(asks(w));
    w.base->start(7, 0, w.now);
    CHECK(w.until(Base::State::Row, 30000));
    w.gates.clear();   // it does not hear that Add was pressed
    CHECK(w.base->add(2, w.now));
    bool there = false;
    for (int i = 0; i < 6000; ++i) w.step(), there |= w.base->channel(w.now) == 2;
    CHECK(there);
}

// More than a search has room for: the strongest, also those heard last.
static void crowded() {
    Base b(random);
    b.find(1000);
    const auto here = [&](uint32_t id, float rssi) {
        const uint8_t body[] = {(uint8_t)id, 0, 0, 0, 0};
        uint8_t out[sx::kMaxPayload];
        lorapkt::Packet p;
        CHECK(lorapkt::decode(out, lorapkt::encode(lorapkt::kTypePairHere, 0, body, sizeof body, out, sizeof out), p));
        b.received(p, rssi, 1100);
    };
    for (uint32_t i = 0; i < pairing::kFound; ++i) here(10 + i, -80 - (float)i);
    here(30, -95);
    CHECK(b.found() == pairing::kFound && b.at(pairing::kFound - 1).id == 17);
    here(31, -40), here(32, -82.5f);
    CHECK(b.found() == pairing::kFound && b.at(0).id == 31 && b.at(4).id == 32 && b.at(pairing::kFound - 1).id == 15);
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
        falseBase.start(7, 0, w.now);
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
        w.base->start(7, 0, w.now);
        if (!w.until(Base::State::Row, 14000) || !real.rows) continue;
        ++shown;
        alike += w.base->row() == real.end->row();
        CHECK(!samePair(w.base->pair(), real.end->pair()));
        if (w.base->row() == real.end->row() || i % 10) continue;
        w.between = nullptr;
        w.base->add(1, w.now);   // the person pressed Add without looking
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

// New exchanges as fast as somebody can ask, their rows never to be seen: one
// in kUnseenMs, and each one given up is shown.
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
        if (!n) continue;
        const bool key = out[2] == lorapkt::kTypePairKey;
        CHECK(key ? now >= pairing::kEveryMs
                  : out[2] == lorapkt::kTypePairNo && (out[n - 1] == (uint8_t)No::Busy || out[n - 1] == (uint8_t)No::Soon));
        if (key) ++keys, different.insert(Bytes(out, out + n));
    }
    CHECK(keys == 7 && (int)different.size() == keys && g.abandoned >= keys - 1 && !g.rows);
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

// What somebody in between tries while the owner looks at one row: look at
// the timer's key, and open the exchange only if its row would fit.
static void guesses() {
    for (bool calledOff : {false, true}) {
        Gate g(18);
        World w;
        w.gates = {&g};
        int started = 0, told = 0;
        const uint32_t from = w.now;
        while (w.now - from < 15000 + pairing::kRowMs) {   // as long as a page tries and shows its row
            const int rows = g.rows;
            w.base->start(18, 0, w.now);
            if (calledOff) {
                w.until(Base::State::Row, 15000);
                started += g.rows != rows;
                w.run(100);   // seen by nobody
            } else {
                for (int i = 0; i < 3000 && !g.end->busy(); ++i) w.step();
                started += g.end->busy();
            }
            told += w.base->refusal() == No::Soon;
            w.base->stop();
            for (int i = 0; i < 20000 && g.end->busy(); ++i) w.step();
        }
        CHECK(started == 1 && told);
        w.now = from + pairing::kUnseenMs;   // and over in time
        w.base->start(18, 0, w.now);
        CHECK(w.until(Base::State::Row, 11000));
        // Called off after it was shown once through: again soon.
        w.run(pairing::kTurnMs);
        w.base->stop();
        w.run(500);
        w.base->start(18, 0, w.now);
        CHECK(w.until(Base::State::Row, 11000));
    }
}

// A stranger with a base station of their own that adds at once: not before
// the owner can have seen the row.
static void inHaste() {
    Gate g(19);
    World w;
    w.gates = {&g};
    w.base->start(19, 0, w.now);
    CHECK(w.until(Base::State::Row, 3000));
    const uint32_t shown = w.now;
    CHECK(w.base->add(2, w.now));
    w.run(pairing::kTurnMs - 1500);
    CHECK(!g.have && !g.stores && g.end->rowLeftMs(w.now));
    CHECK(w.until(Base::State::Added, 5000) && g.have && w.now - shown >= pairing::kTurnMs - 1000);
}

// However many answers a search has room for: one of kAnswers.
static void rooms() {
    uint8_t out[sx::kMaxPayload];
    Timer::Event e;
    for (uint8_t room : {1, (int)pairing::kAnswers, 255}) {
        uint32_t latest = 0;
        for (int i = 0; i < 300; ++i) {
            Gate g(20);
            const uint8_t body[] = {room};
            size_t n = lorapkt::encode(lorapkt::kTypePairFind, 0, body, sizeof body, out, sizeof out);
            g.hears(Bytes(out, out + n), 20000);
            uint32_t at = 0;
            while (at < 60000 && !g.end->send(20000 + at, out, sizeof out, &e)) ++at;
            if (at > latest) latest = at;
        }
        CHECK(room == 1 ? latest < pairing::kAnswerMs : latest >= 3 * pairing::kAnswerMs && latest < pairing::kAnswers * pairing::kAnswerMs);
    }
}

// Not now: said, and the page's Add stays pending until it can be done.
static void refused() {
    Gate g(11);
    World w;
    w.gates = {&g};
    g.no = No::Trial;
    w.base->start(11, 0, w.now);
    CHECK(w.until(Base::State::Failed, 3000) && w.base->why() == Base::Why::Refused && w.base->refusal() == No::Trial);
    g.no = No::None;
    w.base->start(11, 0, w.now);
    CHECK(w.until(Base::State::Row, 3000));
    g.no = No::Round;
    w.base->add(3, w.now);
    w.run(pairing::kTurnMs + 4000);
    CHECK(!g.have && w.base->state() == Base::State::Adding && w.base->refusal() == No::Round);
    g.no = No::None, g.storeFails = true;
    w.run(4000);
    CHECK(!g.have && w.base->state() == Base::State::Adding && w.base->refusal() == No::Storage);
    g.storeFails = false;
    CHECK(w.until(Base::State::Added, 10000) && g.have && g.channel == 3);
    // Nobody presses anything: the page's row ends first, then the timer's.
    {
        Gate h(12);
        w.gates = {&h};
        w.base->start(12, 0, w.now);
        CHECK(w.until(Base::State::Row, 3000));
        CHECK(w.until(Base::State::Failed, pairing::kRowMs + 10) && w.base->why() == Base::Why::Late && h.end->busy());
        w.run(pairing::kAddMoreMs);
        CHECK(!h.end->busy() && !h.have && h.abandoned == 1);
        CHECK(!w.base->add(1, w.now) && w.base->state() == Base::State::Failed);   // no row, no Add
    }
    CHECK(!Base(random).add(1, w.now));
}

// Somebody else's exchange while the owner compares the colours: refused, the
// row stays, and the owner's Add counts. Nor does an Add of another key, or
// one of the pair for another channel.
static void strangers() {
    Gate g(16);
    World w;
    w.gates = {&g};
    w.base->start(16, 0, w.now);
    CHECK(w.until(Base::State::Row, 3000));
    const pairing::Row row = g.end->row();
    World other;   // the same timer, another base station, on the same clock
    other.gates = {&g};
    other.now = w.now;
    for (int i = 0; i < 3; ++i) {
        other.base->start(16, 0, other.now);
        CHECK(other.until(Base::State::Failed, 5000) && other.base->why() == Base::Why::Refused && other.base->refusal() == No::Busy);
        CHECK(g.end->row() == row && g.rows == 1 && !g.abandoned);
        w.now = other.now;
    }
    seal::Pair theirs;
    random(theirs.key, sizeof theirs.key);
    other.base->resume(theirs, 16, 1, other.now);
    other.run(2000);
    CHECK(!g.have && other.base->state() == Base::State::Adding);
    w.now = other.now;
    CHECK(w.base->add(2, w.now) && w.until(Base::State::Added, 3000) && samePair(g.kept, w.base->pair()) && g.channel == 2);
    w.base->resume(g.kept, 16, 3, w.now);
    w.run(5000);
    CHECK(w.base->state() == Base::State::Adding && g.channel == 2 && g.stores == 1);
    w.base->resume(g.kept, 16, 2, w.now);
    CHECK(w.until(Base::State::Added, 3000) && g.stores == 1);
}

// The colours differ, or nobody presses: the timer hears of it, its row goes
// and it is free for another try. Nobody but its base station can say so.
static void cancelled() {
    int heard = 0;
    for (int i = 0; i < 100; ++i) {
        Gate g(17);
        World w;
        w.gates = {&g};
        w.lossPct = i < 50 ? 0 : 20;
        w.base->start(17, 0, w.now);
        if (!w.until(Base::State::Row, 15000)) continue;
        w.run(pairing::kTurnMs);
        w.said.clear();
        if (i % 2) CHECK(w.until(Base::State::Failed, pairing::kRowMs + 10) && w.base->why() == Base::Why::Late);
        else w.base->stop();
        for (int k = 0; k < 1000 && g.end->busy(); ++k) w.step();
        CHECK(!w.lossPct ? !g.end->busy() && g.abandoned == 1 : true);
        heard += !g.end->busy();
        w.run(500);
        CHECK(!w.base->leaving() && w.said.size() == 3);
        if (w.lossPct) continue;
        // At once again, and the old Cancel is worth nothing for the new row.
        const Bytes old = w.said[0];
        w.base->start(17, 0, w.now);
        CHECK(w.until(Base::State::Row, 11000) && g.rows == 2 && g.end->row() == w.base->row());
        g.hears(old, w.now);
        g.hears(make(lorapkt::kTypePairCancel, 17, some(8)), w.now);
        CHECK(g.end->busy() && g.end->row() == w.base->row());
        // Another search or try at once: the timer is told first.
        w.run(pairing::kTurnMs);
        if (i % 4 < 2) w.base->find(w.now);
        else w.base->start(17, 0, w.now);
        CHECK(w.base->leaving() && !w.base->channel(w.now));
        w.run(1000);
        CHECK(g.abandoned == 2 && !w.base->leaving());
        CHECK(i % 4 < 2 ? w.base->state() == Base::State::Finding : w.until(Base::State::Row, 11000));
    }
    CHECK(heard >= 90);
}

// A guest of a timer whose owner is away: nothing is compared, so Add counts at
// once, and an exchange nobody saw keeps the next no longer than any other. An
// older base station is told that it has an owner.
static void guests() {
    Gate g(19);
    g.guest = true, g.owner = "Kim";
    World w;
    w.gates = {&g};
    w.base->find(w.now);
    while (!w.base->found() && w.now < 80000) w.step();
    CHECK(w.base->found() == 1 && w.base->at(0).owned && w.base->at(0).no == No::None && w.base->at(0).guests && !strcmp(w.base->at(0).owner, "Kim"));
    const Bytes& here = w.said.back();
    CHECK(here[2] == lorapkt::kTypePairHere && here[lorapkt::kHeader + 4] == ((uint8_t)No::Paired | 0x80) && !strcmp((const char*)&here[lorapkt::kHeader + 5], "Kim"));
    for (int i = 0; i < 3; ++i) {   // given up at once
        w.base->start(19, 0, w.now);
        CHECK(w.until(Base::State::Row, 11000));
        w.base->stop();
        w.run(500);
        CHECK(!g.end->busy());
    }
    w.base->start(19, 0, w.now);
    CHECK(w.until(Base::State::Row, 11000));
    const uint32_t from = w.now;
    CHECK(w.base->add(3, w.now) && w.until(Base::State::Added, 1000) && w.now - from < 500 && g.stores == 1 && g.channel == 3 && samePair(g.kept, w.base->pair()));
}

// Either end starts again while the pair is added: both end up with it, or neither.
static void restarts() {
    int neither = 0;
    for (int i = 0; i < 300; ++i) {
        Gate g(13);
        World w;
        w.gates = {&g};
        w.lossPct = 30;
        w.base->start(13, 0, w.now);
        if (!w.until(Base::State::Row, 15000)) continue;
        const seal::Pair pending = w.base->pair();   // stored by the base station first
        w.base->add(1, w.now);
        w.run(rnd() % 1500);
        if (i % 2) g.start();
        if (i % 3) w.base.reset(new Base(random)), w.base->resume(pending, 13, 1, w.now);
        const bool done = w.until(Base::State::Added, 30000);
        CHECK(done == g.have && g.stores <= 1);
        if (g.have) CHECK(samePair(g.kept, pending) && g.channel == 1);
        else ++neither;   // the timer started again before it had stored: to be paired anew
    }
    CHECK(neither < 200);
    // A timer that is paired is no other's.
    Gate g(14);
    World w;
    w.gates = {&g};
    w.base->start(14, 0, w.now);
    CHECK(w.until(Base::State::Row, 3000));
    w.base->add(1, w.now);
    CHECK(w.until(Base::State::Added, pairing::kTurnMs + 3000));
    w.base.reset(new Base(random));
    w.run(pairing::kEveryMs);
    w.base->start(14, 0, w.now);
    CHECK(w.until(Base::State::Failed, 3000) && w.base->refusal() == No::Paired);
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
        if (i % 5000 == 0) b.start(15, 0, now);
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
    for (unsigned n : {1u, 3u, 8u}) finds(n);
    inBetween();
    hurried();
    refused();
    strangers();
    cancelled();
    guests();
    guesses();
    inHaste();
    rooms();
    asksAfter();
    crowded();
    restarts();
    junk();
    printf("test_pairing: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
