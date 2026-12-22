// The timer's side of being paired (src/keeper.cpp) with what it stores, the
// random numbers under it, and where a request to a page may come from.
#include <stdio.h>
#include <string.h>

#include <set>
#include <vector>

#include "gate_link.h"
#include "keeper.h"
#include "origin.h"
#include "rng.h"

using pairing::Base;
using pairing::Keeper;
using pairing::No;

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;

struct Memory : pairing::Store {
    Bytes record;
    bool full = false;
    int writes = 0;
    bool save(const uint8_t* r, size_t n) override {
        if (full) return false;
        record.assign(r, r + n), ++writes;
        return true;
    }
    bool erase() override {
        if (full) return false;
        record.clear();
        return true;
    }
};

static uint32_t now = 1000;

static Bytes say(Keeper& k, const uint8_t* d, size_t n, No no = No::None) {   // what the timer sends back
    uint8_t out[sx::kMaxPayload];
    size_t m;
    const Keeper::Got got = k.open(d, n, out, &m, no, now);
    if (got == Keeper::Got::Send) return Bytes(out, out + m);
    m = k.send(now + 10, out, sizeof out);
    return Bytes(out, out + m);
}

// An exchange up to the row; false if the timer does not take part.
static bool toRow(Keeper& k, Base& b, uint32_t id, No no = No::None) {
    now += pairing::kEveryMs;
    b.start(id, now);
    for (int i = 0; i < 4 && b.state() == Base::State::Exchanging; ++i) {
        uint8_t out[sx::kMaxPayload];
        size_t n = b.poll(now, out, sizeof out);
        b.sendDone(now);
        Bytes back = say(k, out, n, no);
        now += 300;
        lorapkt::Packet p;
        if (lorapkt::decode(back.data(), back.size(), p)) b.received(p, 0, now);
    }
    return b.state() == Base::State::Row;
}
static bool add(Keeper& k, Base& b, uint32_t id, uint8_t channel, No no = No::None) {
    uint8_t out[sx::kMaxPayload];
    b.add(b.pair(), id, channel, now);
    size_t n = b.poll(now, out, sizeof out);
    b.sendDone(now);
    Bytes back = say(k, out, n, no);
    now += 300;
    lorapkt::Packet p;
    if (lorapkt::decode(back.data(), back.size(), p)) b.received(p, 0, now);
    return b.state() == Base::State::Added;
}

static Bytes poll() {
    gate::Poll q;
    q.net = gate::kDefaultNet;
    uint8_t out[sx::kMaxPayload];
    size_t n = gate::encodePoll(q, 0, out, sizeof out);
    return Bytes(out, out + n);
}
static bool takes(Keeper& k, const Bytes& d) {
    uint8_t out[sx::kMaxPayload];
    size_t m;
    return k.open(d.data(), d.size(), out, &m, No::None, now) == Keeper::Got::Packet;
}
// Whether a base station with that pair can talk to it.
static bool talks(Keeper& k, const seal::Pair& pair) {
    seal::Base b(gate::kDefaultNet);
    b.pair(pair, rng::fill);
    uint8_t out[sx::kMaxPayload], in[sx::kMaxPayload];
    size_t n = b.hello(out, sizeof out), m;
    Bytes back = say(k, out, n);
    if (b.open(back.data(), back.size(), in, &m) != seal::Base::Got::Session) return false;
    Bytes q = poll();
    n = b.close(q.data(), q.size(), out, sizeof out);
    return takes(k, Bytes(out, out + n));
}

static void whole() {
    Memory store;
    constexpr uint32_t kId = 0xA1B2C3D4;
    Keeper k(kId, gate::kDefaultNet, rng::fill, store);
    k.begin(nullptr, 0);
    CHECK(k.is() == Keeper::Is::Unpaired && takes(k, poll()) && k.channel(false, now) == 0 && k.look(now) == Keeper::Look::None);
    Base b(rng::fill);
    CHECK(!toRow(k, b, kId, No::Battery) && b.refusal() == No::Battery);
    CHECK(toRow(k, b, kId) && k.look(now) == Keeper::Look::Row && k.row() == b.row());
    // The storage refuses, then takes it; on battery by then.
    store.full = true;
    CHECK(!add(k, b, kId, 2, No::Battery) && k.is() == Keeper::Is::Unpaired && b.refusal() == No::Storage && takes(k, poll()));
    store.full = false;
    CHECK(add(k, b, kId, 2, No::Battery) && k.is() == Keeper::Is::Paired && store.writes == 1);
    const seal::Pair first = b.pair();
    CHECK(k.channel(false, now) == 2 && k.channel(true, now) == 0 && k.look(now) == Keeper::Look::None);
    CHECK(!takes(k, poll()) && talks(k, first));
    CHECK(add(k, b, kId, 2) && store.writes == 1);   // again, the answer lost: said, not stored again

    // After a start the same; the record of another timer, or a damaged one, closes it.
    Keeper again(kId, gate::kDefaultNet, rng::fill, store);
    again.begin(store.record.data(), store.record.size());
    CHECK(again.is() == Keeper::Is::Paired && again.channel(false, now) == 2 && talks(again, first) && !takes(again, poll()));
    Keeper another(kId + 1, gate::kDefaultNet, rng::fill, store);
    another.begin(store.record.data(), store.record.size());
    CHECK(another.is() == Keeper::Is::Damaged);
    for (size_t i = 0; i < store.record.size(); ++i) {
        Bytes bad = store.record;
        bad[i] ^= 0x40;
        Keeper c(kId, gate::kDefaultNet, rng::fill, store);
        c.begin(bad.data(), bad.size());
        CHECK(c.is() == Keeper::Is::Damaged && !takes(c, poll()) && !talks(c, first));
        c.begin(store.record.data(), i ? i : 1);
        CHECK(c.is() == Keeper::Is::Damaged);
    }
    // Damaged: nobody pairs until it is opened on its own page.
    Memory own;
    Keeper d(kId, gate::kDefaultNet, rng::fill, own);
    d.begin(store.record.data(), 5);
    CHECK(!toRow(d, b, kId) && b.refusal() == No::Paired);
    d.allow(true, now);
    CHECK(d.look(now) == Keeper::Look::Open && toRow(d, b, kId) && add(d, b, kId, 1) && d.is() == Keeper::Is::Paired);
    CHECK(!d.openLeftMs(now) && d.channel(false, now) == 1);

    // Taking over: refused, opened, the old pair good until Add, then not.
    CHECK(!toRow(again, b, kId) && b.refusal() == No::Paired);
    again.allow(true, now);
    CHECK(again.channel(false, now) == 0 && again.openLeftMs(now) == pairing::kOpenMs);
    CHECK(toRow(again, b, kId) && talks(again, first));
    now += again.openLeftMs(now) - 11000;   // the window ends with the row up: its Add still counts, no new exchange does
    Base late(rng::fill);
    CHECK(toRow(again, late, kId));
    now += 2000;
    CHECK(!again.openLeftMs(now) && add(again, late, kId, 3) && !talks(again, first) && talks(again, late.pair()));
    CHECK(!toRow(again, b, kId));
    // An exchange given up is shown for a while.
    again.allow(true, now);
    now += pairing::kEveryMs;
    b.start(kId, now);
    uint8_t out[sx::kMaxPayload];
    size_t n = b.poll(now, out, sizeof out);
    say(again, out, n);
    now += pairing::kExchangeMs + 10;
    say(again, nullptr, 0);
    CHECK(again.look(now) == Keeper::Look::Tried);
    now += pairing::kTriedMs + 10;
    say(again, nullptr, 0);
    CHECK(again.look(now) == Keeper::Look::Open);
    // Forgotten: open to anybody, also after a start.
    store.full = true;
    CHECK(!again.forget() && again.is() == Keeper::Is::Paired);
    store.full = false;
    CHECK(again.forget() && again.is() == Keeper::Is::Unpaired && store.record.empty() && takes(again, poll()));
    CHECK(again.channel(false, now) == 0);
}

static void bands() {
    for (uint8_t c = 0; c < pairing::kChannels; ++c)
        for (uint8_t o = 0; o < c; ++o) {
            const uint32_t a = pairing::khz(c), b = pairing::khz(o);
            CHECK((a > b ? a - b : b - a) >= 600);
        }
    CHECK(pairing::khz(0) == 2482000);
    // The driver starts nothing that reaches outside the band.
    CHECK(air::inBand(2483200, air::kModulation) && !air::inBand(2483300, air::kModulation));
    CHECK(!air::inBand(2483200, air::Modulation{5, 1625000}) && !air::inBand(2400100, air::kModulation));
}

static void randoms() {
    uint8_t a[100], b[100], seed[rng::kSeed] = {1};
    std::set<Bytes> seen;
    rng::seed(seed);
    rng::fill(a, sizeof a);
    rng::seed(seed);
    rng::fill(b, sizeof b);
    CHECK(!memcmp(a, b, sizeof a));
    seed[31] = 1;
    rng::seed(seed);
    rng::fill(b, sizeof b);
    CHECK(memcmp(a, b, 8));
    int ones = 0;
    for (int i = 0; i < 5000; ++i) {
        rng::fill(a, 8);
        seen.insert(Bytes(a, a + 8));
        for (int k = 0; k < 64; ++k) ones += a[k / 8] >> k % 8 & 1;
    }
    CHECK(seen.size() == 5000 && ones > 158000 && ones < 162000);
}

static void origins() {
    using origin::allowed;
    CHECK(allowed(nullptr, "192.168.4.1") && allowed("", "192.168.4.1"));   // curl
    CHECK(allowed("http://192.168.4.1", "192.168.4.1") && allowed("http://C5-Timer.local", "c5-timer.local"));
    CHECK(allowed("http://192.168.4.1:8080", "192.168.4.1:8080"));
    CHECK(!allowed("http://192.168.4.1:8080", "192.168.4.1") && !allowed("https://example.com", "192.168.4.1"));
    CHECK(!allowed("http://192.168.4.1.example.com", "192.168.4.1") && !allowed("null", "192.168.4.1"));
    CHECK(!allowed("?", "192.168.4.1") && !allowed("http://192.168.4.1", "") && !allowed("http://", "") && !allowed("http://", nullptr));
}

int main() {
    randoms();
    bands();
    whole();
    origins();
    char text[pairing::kRowText];
    pairing::Row r;
    for (auto& c : r.at) c = pairing::Colour::Green;
    pairing::text(r, text);
    CHECK(!strcmp(text, "[\"green\",\"green\",\"green\",\"green\"]"));
    printf("test_keeper: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
