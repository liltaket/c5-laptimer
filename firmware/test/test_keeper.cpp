// The timer's side of being paired (src/keeper.cpp) with what it stores, the
// random numbers under it, and where a request to a page may come from.
#include <stdio.h>
#include <string.h>

#include <set>
#include <string>
#include <vector>

#include "gate_link.h"
#include "keeper.h"
#include "origin.h"
#include "rng.h"

using pairing::Base;
using pairing::Keeper;
using pairing::No;
using pairing::Plug;

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;

struct Memory : pairing::Store {
    Bytes record;
    std::string owner;
    bool full = false;
    int writes = 0;
    bool save(const uint8_t* r, size_t n) override {
        if (full) return false;
        record.assign(r, r + n), ++writes;
        owner.clear();
        return true;
    }
    bool saveOwner(const char* name) override { return full ? false : (owner = name, true); }
    bool erase() override {
        if (full) return false;
        record.clear();
        owner.clear();
        return true;
    }
};

static uint32_t now = 1000;

static Bytes say(Keeper& k, const uint8_t* d, size_t n, No no = No::None) {   // what the timer sends back
    uint8_t out[sx::kMaxPayload];
    size_t m;
    const Keeper::Got got = n ? k.open(d, n, out, &m, no, false, now) : Keeper::Got::Nothing;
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
    now += pairing::kTurnMs;
    if (!b.add(channel, now)) {   // the row is over: said again
        const seal::Pair p = b.pair();
        b.resume(p, id, channel, now);
    }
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
    return k.open(d.data(), d.size(), out, &m, No::None, false, now) == Keeper::Got::Packet;
}
// The next packet of a base station, and what comes back to it.
struct Station {
    seal::Base end{gate::kDefaultNet};
    Bytes last;
    explicit Station(const seal::Pair& p) { end.pair(p, rng::fill); }
    Bytes hello() {
        uint8_t out[sx::kMaxPayload];
        size_t n = end.hello(out, sizeof out);
        return Bytes(out, out + n);
    }
    seal::Base::Got takes(const Bytes& back) {
        uint8_t in[sx::kMaxPayload];
        size_t m;
        return end.open(back.data(), back.size(), in, &m);
    }
    bool begins(Keeper& k) {
        const Bytes h = hello();
        return takes(say(k, h.data(), h.size())) == seal::Base::Got::Session;
    }
    Bytes polls() {
        uint8_t out[sx::kMaxPayload];
        const Bytes q = poll();
        size_t n = end.close(q.data(), q.size(), out, sizeof out);
        return last = Bytes(out, out + n);
    }
};
// Whether a base station with that pair can talk to it.
static bool talks(Keeper& k, const seal::Pair& pair) {
    Station s(pair);
    return s.begins(k) && takes(k, s.polls());
}
constexpr uint32_t kId = 0xA1B2C3D4;
struct Fresh {   // a timer whose power has just come on
    Memory store;
    Keeper k{kId, gate::kDefaultNet, rng::fill, store};
    explicit Fresh(bool cold = true, Plug at = Plug::Other) {
        k.begin(nullptr, 0, "", cold);
        k.plug(Plug::Unknown, now);
        k.plug(at, now);
    }
    seal::Pair paired() {
        Base b(rng::fill);
        CHECK(toRow(k, b, kId) && add(k, b, kId, 2));
        return b.pair();
    }
};

static void whole() {
    Fresh f;
    Keeper& k = f.k;
    Memory& store = f.store;
    CHECK(k.is() == Keeper::Is::Unpaired && takes(k, poll()) && k.channel(false) == 0 && k.look(now) == Keeper::Look::Open);
    Base b(rng::fill);
    CHECK(!toRow(k, b, kId, No::Dark) && b.refusal() == No::Dark);
    CHECK(toRow(k, b, kId) && k.look(now) == Keeper::Look::Row && k.row() == b.row());
    // The storage refuses, then takes it; without a cable by then.
    store.full = true;
    CHECK(!add(k, b, kId, 2, No::Dark) && k.is() == Keeper::Is::Unpaired && b.refusal() == No::Storage && takes(k, poll()));
    store.full = false;
    CHECK(add(k, b, kId, 2, No::Dark) && k.is() == Keeper::Is::Paired && store.writes == 1);
    const seal::Pair first = b.pair();
    CHECK(k.channel(false) == 2 && k.channel(true) == 0 && k.look(now) == Keeper::Look::None);
    CHECK(!takes(k, poll()) && talks(k, first));
    CHECK(add(k, b, kId, 2) && store.writes == 1);    // again, the answer lost: said, not stored again
    CHECK(!add(k, b, kId, 3) && k.channel(false) == 2 && store.writes == 1);   // a pair has one channel

    // Its owner's name goes to those who search, not in a round.
    CHECK(!k.setOwner("a\"b") && !k.setOwner("a&b") && !k.setOwner("1234567890123456789012345") && k.setOwner("Kim"));
    auto found = [&](No no) {
        Base s(rng::fill);
        now += pairing::kHereMs;
        s.find(now);
        uint8_t out[sx::kMaxPayload];
        size_t n = s.poll(now, out, sizeof out);
        k.open(out, n, out, &n, no, false, now);
        now += 2000;
        n = k.send(now, out, sizeof out);
        lorapkt::Packet p;
        if (lorapkt::decode(out, n, p)) s.received(p, 0, now);
        return s.found() ? s.at(0) : pairing::Found();
    };
    CHECK(found(No::None).no == No::Paired && !strcmp(found(No::Dark).owner, "Kim") && !found(No::Round).id);

    // After a start the same; the record of another timer, or a damaged one, closes it.
    Keeper again(kId, gate::kDefaultNet, rng::fill, store);
    again.begin(store.record.data(), store.record.size(), store.owner.c_str(), true);
    CHECK(again.is() == Keeper::Is::Paired && again.channel(false) == 2 && talks(again, first) && !takes(again, poll()));
    CHECK(!strcmp(again.owner(), "Kim"));
    Keeper another(kId + 1, gate::kDefaultNet, rng::fill, store);
    another.begin(store.record.data(), store.record.size(), "", true);
    CHECK(another.is() == Keeper::Is::Damaged);
    for (size_t i = 0; i < store.record.size(); ++i) {
        Bytes bad = store.record;
        bad[i] ^= 0x40;
        Keeper c(kId, gate::kDefaultNet, rng::fill, store);
        c.begin(bad.data(), bad.size(), "", true);
        CHECK(c.is() == Keeper::Is::Damaged && !takes(c, poll()) && !talks(c, first));
        c.begin(store.record.data(), i ? i : 1, "", true);
        CHECK(c.is() == Keeper::Is::Damaged);
    }
    // Damaged: nobody pairs until it is forgotten on its own page, which it
    // allows: no base station can unlock it.
    Memory own;
    Keeper d(kId, gate::kDefaultNet, rng::fill, own);
    d.begin(store.record.data(), 5, "", true);
    d.plug(Plug::Other, now);
    CHECK(!toRow(d, b, kId) && b.refusal() == No::Paired && d.cableMay(now));
    CHECK(d.forget(now) && toRow(d, b, kId) && add(d, b, kId, 1) && d.is() == Keeper::Is::Paired && d.channel(false) == 1);
}

// A timer nobody owns can be paired for a while after its power came on, and
// nobody can bring that about with a radio.
static void window() {
    Base b(rng::fill);
    {
        Fresh f;
        CHECK(f.k.openLeftMs(now) == pairing::kOpenMs);
        now += pairing::kOpenMs - pairing::kEveryMs - 5000;
        CHECK(toRow(f.k, b, kId));   // the last moment: its Add counts after the end too
        now += 5000;
        CHECK(!f.k.openLeftMs(now) && add(f.k, b, kId, 1));
    }
    Fresh f;
    now += pairing::kOpenMs;
    CHECK(!toRow(f.k, b, kId) && b.refusal() == No::Closed && f.k.look(now) == Keeper::Look::None && takes(f.k, poll()));
    f.k.plug(Plug::Unknown, now), f.k.plug(Plug::Other, now);   // no reading for a moment is no plug
    CHECK(!f.k.openLeftMs(now));
    f.k.plug(Plug::None, now), f.k.plug(Plug::Other, now);
    CHECK(f.k.openLeftMs(now) && toRow(f.k, b, kId));
    Fresh warm(false);   // the program alone started again
    CHECK(!warm.k.openLeftMs(now) && !toRow(warm.k, b, kId) && b.refusal() == No::Closed);
    Fresh battery(true, Plug::None);
    CHECK(!battery.k.openLeftMs(now));
    battery.k.plug(Plug::Usb, now);
    CHECK(battery.k.openLeftMs(now));
}

// Somebody else, also while the owner compares the colours.
static void strangers() {
    Fresh f;
    Base owner(rng::fill), other(rng::fill);
    CHECK(toRow(f.k, owner, kId));
    const pairing::Row row = f.k.row();
    CHECK(!toRow(f.k, other, kId) && other.refusal() == No::Busy && f.k.row() == row && f.k.look(now) == Keeper::Look::Row);
    CHECK(add(f.k, owner, kId, 3) && talks(f.k, owner.pair()));
    CHECK(!toRow(f.k, other, kId) && other.refusal() == No::Paired);
    // A row that ends without Add is shown as a try.
    Fresh g;
    CHECK(toRow(g.k, owner, kId));
    now += pairing::kRowMs;
    say(g.k, nullptr, 0);
    CHECK(g.k.look(now) == Keeper::Look::Open);   // the row is over on the page
    now += pairing::kAddMs;
    say(g.k, nullptr, 0);
    CHECK(g.k.look(now) == Keeper::Look::Tried);
    now += pairing::kTriedMs + 10;
    say(g.k, nullptr, 0);
    CHECK(g.k.look(now) == Keeper::Look::Open);
}

// The three ways a pair ends, and what a cable may do.
static void ends() {
    Fresh f;
    Keeper& k = f.k;
    f.k.unlock(now);
    CHECK(!k.unlockedLeftMs(now) && k.cableMay(now));   // nobody's: as before
    const seal::Pair pair = f.paired();
    CHECK(!k.cableMay(now) && k.setOwner("Kim"));
    k.unlock(now);
    CHECK(k.cableMay(now) && k.unlockedLeftMs(now) == pairing::kUnlockMs);
    now += pairing::kUnlockMs;
    CHECK(!k.cableMay(now));
    f.store.full = true;
    CHECK(!k.forget(now) && k.is() == Keeper::Is::Paired && talks(k, pair));
    f.store.full = false;
    CHECK(k.forget(now) && k.is() == Keeper::Is::Unpaired && f.store.record.empty() && f.store.owner.empty() && !*k.owner());
    CHECK(takes(k, poll()) && k.channel(false) == 0 && k.openLeftMs(now) == pairing::kOpenMs && !talks(k, pair));

    // The plug in, out and in again: USB only, and not slowly.
    f.paired();
    auto plugs = [&](Plug p, uint32_t after) { now += after, k.plug(p, now); };
    plugs(Plug::None, 1000), plugs(Plug::Other, 1000), plugs(Plug::None, 1000), plugs(Plug::Other, 1000);
    CHECK(k.is() == Keeper::Is::Paired);
    plugs(Plug::None, 1000), plugs(Plug::Usb, 1000), plugs(Plug::None, 5000), plugs(Plug::Usb, pairing::kUsbMs);
    CHECK(k.is() == Keeper::Is::Paired);
    plugs(Plug::Unknown, 1000), plugs(Plug::Usb, 1000);
    CHECK(k.is() == Keeper::Is::Paired);
    plugs(Plug::None, 1000), plugs(Plug::Usb, pairing::kUsbMs - 4000);
    CHECK(k.is() == Keeper::Is::Unpaired && k.openLeftMs(now) && f.store.record.empty());
    // Its own base station ends it: gone from the storage at once, or not at
    // all; the pair still says so, also a second time, and then it is over.
    Station own(f.paired());
    CHECK(k.setOwner("Kim") && own.begins(k));
    f.store.full = true;
    CHECK(!k.leave(now) && takes(k, own.polls()) && !f.store.record.empty());
    f.store.full = false;
    CHECK(k.leave(now) && f.store.record.empty() && f.store.owner.empty());
    for (int i = 0; i < 3; ++i) {
        CHECK(takes(k, own.polls()) && k.leave(now) && !k.setOwner("Bo"));
        const Bytes q = poll();   // any packet
        uint8_t out[sx::kMaxPayload], in[sx::kMaxPayload];
        size_t n = k.close(q.data(), q.size(), out, sizeof out);
        CHECK(own.end.open(out, n, in, &n) == seal::Base::Got::Packet);
        now += 1500, k.send(now, out, sizeof out);
    }
    CHECK(k.is() == Keeper::Is::Paired && f.store.owner.empty());
    now += pairing::kLeaveMs, say(k, nullptr, 0), now += 20;
    CHECK(k.is() == Keeper::Is::Unpaired && !*k.owner() && k.openLeftMs(now) && !k.leave(now) && takes(k, poll()));

    // At a start with the plug in, that is not the first time.
    f.paired();
    Keeper again(kId, gate::kDefaultNet, rng::fill, f.store);
    again.begin(f.store.record.data(), f.store.record.size(), "", true);
    again.plug(Plug::Usb, now), again.plug(Plug::None, now + 1000), again.plug(Plug::Usb, now + 2000);
    CHECK(again.is() == Keeper::Is::Paired);
}

// A poll it missed, recorded by somebody, is worth nothing after a silence,
// whatever they play to it meanwhile.
static void recorded() {
    for (bool hellos : {false, true}) {
        Fresh f;
        Station s(f.paired());
        const Bytes h = s.hello();
        CHECK(s.takes(say(f.k, h.data(), h.size())) == seal::Base::Got::Session);
        for (int i = 0; i < 20; ++i, now += pairing::kSessionMs - 1000) CHECK(takes(f.k, s.polls()));
        now -= pairing::kSessionMs - 1000;
        const Bytes missed = s.polls();
        {
            Fresh g;   // in time it counts: the base station may send it no sooner
            Station t(g.paired());
            CHECK(t.begins(g.k) && takes(g.k, t.polls()));
        }
        for (int i = 0; i < 6; ++i) {
            now += pairing::kSessionMs / 6 + 1;
            if (hellos) say(f.k, h.data(), h.size());
        }
        CHECK(!takes(f.k, missed));
        // Its base station is asked for a hello, and goes on.
        const Bytes q = s.polls();
        CHECK(s.takes(say(f.k, q.data(), q.size())) == seal::Base::Got::Ask && s.begins(f.k) && takes(f.k, s.polls()));
        CHECK(!takes(f.k, missed));
    }
    // In update mode the session stays: its fast part has none to start.
    Fresh f;
    Station s(f.paired());
    CHECK(s.begins(f.k) && takes(f.k, s.polls()));
    now += 60000;
    const Bytes q = s.polls();
    uint8_t out[sx::kMaxPayload];
    size_t m;
    CHECK(f.k.open(q.data(), q.size(), out, &m, No::Trial, true, now) == Keeper::Got::Packet);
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
    // A site's own name, pointed at this device: Origin and Host are the same.
    for (const char* host : {"evil.example", "evil.example:80", "192.168.4.1.evil.example", "local", "evil.localhost.example"}) {
        const std::string from = std::string("http://") + host;
        CHECK(allowed(from.c_str(), host) == !strcmp(host, "local"));   // one without a dot is nobody's
    }
    CHECK(allowed("http://localhost:8080", "localhost:8080") && allowed("http://[::1]:8080", "[::1]:8080") && allowed("http://c5", "c5"));
    CHECK(!allowed("http://.local", ".local") && !allowed("http://evillocal.com", "evillocal.com") && !allowed("http://:80", ":80"));
    CHECK(!allowed("?", "192.168.4.1") && !allowed("http://192.168.4.1", "") && !allowed("http://", "") && !allowed("http://", nullptr));
}

int main() {
    randoms();
    bands();
    whole();
    window();
    strangers();
    ends();
    recorded();
    origins();
    char text[pairing::kRowText];
    pairing::Row r;
    for (auto& c : r.at) c = pairing::Colour::Yellow;
    pairing::text(r, text);
    CHECK(!strcmp(text, "[\"yellow\",\"yellow\",\"yellow\",\"yellow\"]"));
    printf("test_keeper: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
