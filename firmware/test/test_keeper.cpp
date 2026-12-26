// The timer's side of being paired (src/keeper.cpp) with what it stores, the
// random numbers under it, and where a request to a page may come from.
#include <stdio.h>
#include <string.h>

#include <memory>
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

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;

struct Memory : pairing::Store {
    struct Place {
        Bytes record;
        std::string name;
        bool onlyOwn = false;
        Keeper::Stored stored() const { return {record.data(), record.size(), name.c_str(), onlyOwn}; }
    } owner;
    bool full = false;
    int writes = 0;
    bool save(const uint8_t* r, size_t n) override {
        if (full) return false;
        owner = Place();
        owner.record.assign(r, r + n), ++writes;
        return true;
    }
    bool saveName(const char* name) override { return full ? false : (owner.name = name, ++writes, true); }
    bool saveOnlyOwn(bool on) override { return full ? false : (owner.onlyOwn = on, ++writes, true); }
    bool move(const uint8_t* r, size_t n) override { return full ? false : (owner.record.assign(r, r + n), ++writes, true); }
    bool erase() override { return full ? false : (owner = Place(), true); }
};

static uint32_t now = 1000;
static uint16_t flewS = pairing::kNotFlown;
static Keeper::Now with(No no, bool updating = false) { return {no, updating, flewS}; }

static Bytes say(Keeper& k, const uint8_t* d, size_t n, No no = No::None) {   // what the timer sends back
    uint8_t out[sx::kMaxPayload];
    size_t m;
    const Keeper::Got got = n ? k.open(d, n, out, &m, with(no), now) : Keeper::Got::Nothing;
    if (got == Keeper::Got::Send) return Bytes(out, out + m);
    m = k.send(now + 10, out, sizeof out);
    return Bytes(out, out + m);
}

// An exchange up to the row; false if the timer does not take part.
static bool toRow(Keeper& k, Base& b, uint32_t id, No no = No::None) {
    now += pairing::kEveryMs;
    b.start(id, k.channel(false, now), now);
    for (int i = 0; i < 16 && b.state() == Base::State::Exchanging; ++i) {
        uint8_t out[sx::kMaxPayload];
        const size_t n = b.poll(now, out, sizeof out);
        if (n) b.sendDone(now);
        Bytes back = say(k, out, n, no);
        now += 300;
        lorapkt::Packet p;
        if (lorapkt::decode(back.data(), back.size(), p)) b.received(p, 0, now);
    }
    return b.state() == Base::State::Row;
}
static bool add(Keeper& k, Base& b, uint32_t id, uint8_t channel, No no = No::None, uint32_t seenMs = pairing::kTurnMs) {
    uint8_t out[sx::kMaxPayload];
    now += seenMs;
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
    return k.open(d.data(), d.size(), out, &m, with(No::None), now) == Keeper::Got::Packet;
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
struct Fresh {   // a timer, with what is stored
    Memory store;
    std::unique_ptr<Keeper> own;
    Keeper* operator->() { return own.get(); }
    Keeper& operator*() { return *own; }
    Fresh() { start(); }
    void start() {
        own.reset(new Keeper(kId, gate::kDefaultNet, rng::fill, store));
        own->begin(store.owner.stored());
    }
    seal::Pair paired(uint8_t channel = 2) {
        Base b(rng::fill);
        now += pairing::kUnseenMs;
        CHECK(toRow(*own, b, kId) && add(*own, b, kId, channel));
        return b.pair();
    }
    void passes(uint32_t ms) { now += ms, say(*own, nullptr, 0); }
    // Somebody else comes. Nobody compares anything.
    seal::Pair guest(uint8_t channel = 2) {
        Base b(rng::fill);
        CHECK(toRow(*own, b, kId) && add(*own, b, kId, channel, No::None, 0) && own->guest());
        return b.pair();
    }
};
// What a search finds of it.
static pairing::Found found(Keeper& k, No no = No::None) {
    Base s(rng::fill);
    now += pairing::kHereMs;
    s.find(now);
    uint8_t out[sx::kMaxPayload];
    size_t n = s.poll(now, out, sizeof out);
    s.sendDone(now);
    k.open(out, n, out, &n, with(no), now);
    now += 2000;
    n = k.send(now, out, sizeof out);
    lorapkt::Packet p;
    if (lorapkt::decode(out, n, p)) s.received(p, 0, now);
    return s.found() ? s.at(0) : pairing::Found();
}

static void whole() {
    Fresh f;
    Memory& store = f.store;
    CHECK(f->is() == Keeper::Is::Unowned && !f->paired() && takes(*f, poll()) && f->channel(false, now) == 0 && f->look(now) == Keeper::Look::None);
    CHECK(!found(*f).owned && found(*f).no == No::None && found(*f, No::Round).no == No::Round);
    CHECK(!f->remove());
    Base b(rng::fill);
    CHECK(!toRow(*f, b, kId, No::Dark) && b.refusal() == No::Dark);
    CHECK(toRow(*f, b, kId) && f->look(now) == Keeper::Look::Row && f->row() == b.row() && b.rowLeftMs(now) > 19000 && b.rowLeftMs(now) <= pairing::kRowMs);
    // The storage refuses, then takes it; without a cable by then.
    store.full = true;
    CHECK(!add(*f, b, kId, 2, No::Dark) && f->is() == Keeper::Is::Unowned && b.refusal() == No::Storage && takes(*f, poll()) && !f->made());
    store.full = false;
    CHECK(add(*f, b, kId, 2, No::Dark) && f->is() == Keeper::Is::Owned && store.writes == 1 && f->made() == 1);
    const seal::Pair first = b.pair();
    CHECK(f->channel(false, now) == 2 && f->channel(true, now) == 0 && f->look(now) == Keeper::Look::None && !f->guest());
    CHECK(!takes(*f, poll()) && talks(*f, first));
    CHECK(add(*f, b, kId, 2) && store.writes == 1);    // again, the answer lost: said, not stored again
    CHECK(!add(*f, b, kId, 3) && f->channel(false, now) == 2 && store.writes == 1);   // a pair has one channel

    // Its owner's name goes to those who search, not in a round.
    CHECK(!f->setName("a\"b") && !f->setName("a&b") && !f->setName("1234567890123456789012345") && f->setName("Kim"));
    CHECK(found(*f).no == No::None && found(*f).owned && !strcmp(found(*f, No::Dark).owner, "Kim") && !found(*f, No::Round).id);

    // After a start the same; the record of another timer, or a damaged one, closes it.
    f.start();
    CHECK(f->is() == Keeper::Is::Owned && f->channel(false, now) == 2 && talks(*f, first) && !takes(*f, poll()) && !strcmp(f->owner(), "Kim"));
    Keeper another(kId + 1, gate::kDefaultNet, rng::fill, store);
    another.begin(store.owner.stored());
    CHECK(another.is() == Keeper::Is::Damaged);
    for (size_t i = 0; i < store.owner.record.size(); ++i) {
        Memory::Place bad = store.owner;
        bad.record[i] ^= 0x40;
        Memory none;
        Keeper c(kId, gate::kDefaultNet, rng::fill, none);
        c.begin(bad.stored());
        CHECK(c.is() == Keeper::Is::Damaged && !takes(c, poll()) && !talks(c, first));
        Keeper::Stored part = store.owner.stored();
        part.n = i ? i : 1;
        Keeper d(kId, gate::kDefaultNet, rng::fill, none);
        d.begin(part);
        CHECK(d.is() == Keeper::Is::Damaged);
    }
    // Damaged: nobody has it until its page removes the owner, however long it is alone.
    Fresh d;
    d.store.owner.record.assign(5, 1);
    d.start();
    d.passes(pairing::kGuestGoneMs);
    CHECK(d->is() == Keeper::Is::Damaged && !toRow(*d, b, kId) && b.refusal() == No::Paired && found(*d).no == No::Paired);
    CHECK(d->remove() && toRow(*d, b, kId) && add(*d, b, kId, 1) && d->is() == Keeper::Is::Owned);
}

// When somebody else may use it, and what a search hears of that.
static void openToAll() {
    Base b(rng::fill);
    Fresh f;
    Station owner(f.paired(1));
    CHECK(f->setName("Kim") && owner.begins(*f) && takes(*f, owner.polls()));
    pairing::Found seen = found(*f);
    CHECK(seen.owned && seen.guests && seen.no == No::None && seen.channel == 1 && !strcmp(seen.owner, "Kim"));
    CHECK(!seen.use.guest && !seen.use.hadGuest && seen.use.flewS == pairing::kNotFlown);
    for (uint16_t s : {0, 61, 0x1234, 0xFFFE}) {
        flewS = s;
        CHECK(found(*f).use.flewS == s && found(*f).no == No::None);
    }
    flewS = pairing::kNotFlown;
    // Its owner is there, and says nothing against it. A round and an update do.
    CHECK(owner.begins(*f) && takes(*f, owner.polls()) && f->against(with(No::None)) == No::None && f->against(with(No::Dark)) == No::None);   // no colours to see
    for (const No no : {No::Round, No::Trial}) CHECK(f->against(with(no)) == no && !toRow(*f, b, kId, no));
    CHECK(!found(*f, No::Round).id && found(*f, No::Trial).no == No::Trial);
    CHECK(owner.begins(*f) && takes(*f, owner.polls()) && !f->guest());
    // Nobody's: the first is its owner.
    Fresh g;
    g.paired();
    CHECK(g->is() == Keeper::Is::Owned && !g->guest());
    // A long name has room for the rest: cut between two characters, for this end only.
    const char* const kLong[] = {"123456789012345678901234", "1234567890123456789\xC3\xA5" "123", "12345678901234567890\xC3\xA5" "12"};
    for (const char* name : kLong) {
        CHECK(g->setName(name));
        seen = found(*g);
        const size_t n = strlen(seen.owner);
        CHECK(seen.guests && seen.no == No::None && n >= 17 && n <= 18 && !strncmp(seen.owner, name, n) && ((uint8_t)name[n] & 0xC0) != 0x80 && !strcmp(g->owner(), name));
    }
}

// Its owner lets nobody else use it: stored, and it holds with them away.
static void onlyItsOwner() {
    Base b(rng::fill);
    Fresh f;
    CHECK(!f->setOnlyOwn(true) && !f->onlyOwn());   // nobody's
    Station owner(f.paired(1));
    CHECK(owner.begins(*f) && (owner.end.said() & seal::kCanOnlyOwn) && !(owner.end.said() & seal::kOnlyOwn));
    f.store.full = true;
    CHECK(!f->setOnlyOwn(true) && !f->onlyOwn() && f->against(with(No::None)) == No::None);
    f.store.full = false;
    CHECK(f->setOnlyOwn(true) && f->onlyOwn() && f.store.owner.onlyOwn);
    CHECK(owner.begins(*f) && (owner.end.said() & seal::kOnlyOwn) && takes(*f, owner.polls()));   // it is told
    const int writes = f.store.writes;
    CHECK(f->setOnlyOwn(true) && f.store.writes == writes);
    f.start();
    now += pairing::kUnseenMs;
    CHECK(f->onlyOwn() && f->against(with(No::None)) == No::Own && !toRow(*f, b, kId) && b.refusal() == No::Own);
    CHECK(found(*f).no == No::Own && found(*f).owned && found(*f).guests);
    CHECK(owner.begins(*f) && (owner.end.said() & seal::kOnlyOwn));
    CHECK(f->setOnlyOwn(false) && !f.store.owner.onlyOwn && owner.begins(*f) && !(owner.end.said() & seal::kOnlyOwn));
    // Not for a guest to say, and not in the middle of one's turn.
    f.guest(2);
    CHECK(!f->setOnlyOwn(true) && !f->onlyOwn());
    f->endGuest(now);
    // It ends with its owner.
    CHECK(f->setOnlyOwn(true) && f->remove() && !f->onlyOwn() && !f.store.owner.onlyOwn);
    f.paired();
    CHECK(!f->onlyOwn() && f->against(with(No::None)) == No::None);
}

// A guest: their packets as an owner's, the owner's told apart, on their own
// channel now and then. Nothing of a guest is stored.
static void visits() {
    Fresh f;
    const seal::Pair ownerPair = f.paired(1);
    Station owner(ownerPair);
    CHECK(f->setName("Kim") && owner.begins(*f) && !(owner.end.said() & seal::kBorrowed) && takes(*f, owner.polls()));
    const int writes = f.store.writes;
    const Bytes record = f.store.owner.record;
    // Without colours: Add at once, and the lights show nothing of it.
    Base b(rng::fill);
    CHECK(toRow(*f, b, kId, No::Dark) && f->look(now) == Keeper::Look::None && f->channel(false, now) == 1);
    CHECK(add(*f, b, kId, 3, No::Dark, 0) && f->guest() && f->is() == Keeper::Is::Owned && f->made() == 2);
    Station guest(b.pair());
    CHECK(guest.begins(*f) && (guest.end.said() & seal::kBorrowed) && takes(*f, guest.polls()));
    CHECK(f->setName("Alex") && !strcmp(f->guestName(), "Alex") && !strcmp(f->owner(), "Kim"));
    CHECK(f.store.writes == writes && f.store.owner.record == record && f.store.owner.name == "Kim");
    // Found, it is Kim's, and somebody uses it.
    CHECK(!strcmp(found(*f).owner, "Kim") && found(*f).no == No::None && found(*f).use.guest && found(*f).use.hadGuest);
    uint8_t out[sx::kMaxPayload], in[sx::kMaxPayload];
    size_t n;
    auto calls = [&] {
        const Bytes q = owner.polls();
        return f->open(q.data(), q.size(), out, &n, with(No::None), now) == Keeper::Got::Call;
    };
    auto answers = [&](Station& to, Station& notTo) {
        const Bytes a = poll();
        const size_t size = f->close(a.data(), a.size(), out, sizeof out);
        return notTo.end.open(out, size, in, &n) != seal::Base::Got::Packet && to.end.open(out, size, in, &n) == seal::Base::Got::Packet;
    };
    CHECK(owner.begins(*f) && calls() && answers(owner, guest));
    CHECK(guest.begins(*f) && takes(*f, guest.polls()) && answers(guest, owner));
    CHECK(!takes(*f, poll()));
    // Where it listens: a moment at the owner's in kCallEveryMs, longer when called.
    unsigned there = 0, longest = 0, run = 0;
    for (unsigned i = 0; i < 100000; ++i, ++now) {
        const uint8_t c = f->channel(false, now);
        CHECK(c == 1 || c == 3);
        run = c == 1 ? run + 1 : 0;
        there += c == 1, longest = run > longest ? run : longest;
    }
    CHECK(there >= 9 * pairing::kCallMs && there <= 11 * pairing::kCallMs && longest <= pairing::kCallMs);
    CHECK(f->channel(true, now) == 0);
    longest = run = 0;
    for (unsigned i = 0; i < 60000; ++i, ++now) {
        run = f->channel(false, now) == 1 ? run + 1 : 0;
        longest = run > longest ? run : longest;
        if (run && i % 200 == 0) owner.begins(*f);   // and never a poll after it
    }
    CHECK(longest > pairing::kCallMs && longest <= pairing::kCallMs + pairing::kCallMoreMs);
    // Its owner's number is open to all: a packet with it alone keeps nobody waiting.
    there = 0;
    for (unsigned i = 0; i < 100000; ++i, ++now) {
        there += f->channel(false, now) == 1;
        if (i % 100) continue;
        for (uint8_t type : {lorapkt::kTypeHello, lorapkt::kTypeGatePoll}) {
            Bytes junk = type == lorapkt::kTypeHello ? owner.hello() : owner.polls();
            for (size_t k = 6; k < junk.size(); ++k) junk[k] ^= 0x55;
            f->open(junk.data(), junk.size(), out, &n, with(No::None), now);
        }
    }
    CHECK(there <= 11 * pairing::kCallMs && !f->guestOver(now));
    // Its owner takes it back: it stays with the guest, to tell them, kBackMs at most.
    while (f->channel(false, now) != 1) ++now;
    CHECK(owner.begins(*f) && f->channel(false, now) == 1 && calls() && answers(owner, guest) && f->channel(false, now) == 3);
    CHECK(!f->back());
    f->ownerBack(now);
    CHECK(f->back() && !f->guestOver(now) && f->against(with(No::None)) == No::Paired && !f->backFor(1, now) && f->backFor(0, now));
    now += pairing::kBackMs - 1, f->ownerBack(now);   // said again: no longer for that
    CHECK(!f->guestOver(now) && f->channel(false, now) == 3 && guest.begins(*f) && takes(*f, guest.polls()));
    ++now;
    CHECK(f->guestOver(now));
    f->endGuest(now), f->endGuest(now);
    CHECK(!f->guest() && !f->back() && !f->guestOver(now) && f->channel(false, now) == 1 && !*f->guestName());
    CHECK(guest.begins(*f) && !takes(*f, guest.polls()) && !f->wasOther() && owner.begins(*f) && takes(*f, owner.polls()) && f.store.writes == writes);
    f->ownerBack(now);   // nobody to end
    CHECK(!f->back() && !f->backFor(0, now) && !found(*f).use.guest && found(*f).use.hadGuest);

    // The next one takes it from the first, who is only told so for a while.
    auto told = [&](Station& s) {
        const Bytes q = s.polls();
        return f->open(q.data(), q.size(), out, &n, with(No::None), now) == Keeper::Got::Was;
    };
    f.passes(pairing::kWasMs);
    CHECK(!guest.begins(*f));
    Station first(f.guest(3));
    CHECK(first.begins(*f) && takes(*f, first.polls()) && f->setName("Alex"));
    const pairing::Found firsts = found(*f);
    Station second(f.guest(2));
    CHECK(firsts.use.net && found(*f).use.net && found(*f).use.net != firsts.use.net);   // whose turn it is
    CHECK(f->guest() && first.begins(*f) && told(first) && f->wasOther() && answers(first, second));
    CHECK(second.begins(*f) && takes(*f, second.polls()) && answers(second, first) && !*f->guestName());
    f.passes(pairing::kWasMs);
    CHECK(!first.begins(*f) && !told(first) && second.begins(*f) && takes(*f, second.polls()));
    // One nobody heard since it came has not so long.
    f.guest(3);
    f.passes(pairing::kMeetMs - 500);   // it came a moment ago
    CHECK(!f->guestOver(now));
    f.passes(500);
    CHECK(f->guestOver(now));
    f->endGuest(now);
    second = Station(f.guest(2));
    CHECK(second.begins(*f) && takes(*f, second.polls()));
    // After ten minutes there is none, however the clock goes on.
    f.passes(pairing::kGuestGoneMs - 20);   // say() looks 10 ms ahead
    CHECK(!f->guestOver(now) && second.begins(*f) && takes(*f, second.polls()));   // heard: from there again
    f.passes(pairing::kGuestGoneMs - 20);
    CHECK(!f->guestOver(now));
    f.passes(20);
    CHECK(f->guestOver(now));
    now += 0x80000000, say(*f, nullptr, 0);
    CHECK(f->guestOver(now));
    f->endGuest(now);
    // A start ends it.
    Station third(f.guest(3));
    CHECK(third.begins(*f));
    f.start();
    CHECK(!f->guest() && f->is() == Keeper::Is::Owned && f->channel(false, now) == 1 && !third.begins(*f) && owner.begins(*f) && !strcmp(f->owner(), "Kim"));
    CHECK(!found(*f).use.guest && !found(*f).use.hadGuest);
    // The guest is done: the timer still says so, and then it is its owner's.
    Station other(f.guest(3));
    CHECK(other.begins(*f) && f->leave(now) && !f.store.owner.record.empty() && takes(*f, other.polls()) && answers(other, owner));
    now += pairing::kLeaveMs, say(*f, nullptr, 0), now += 20;
    CHECK(!f->guest() && f->channel(false, now) == 1 && !other.begins(*f) && owner.begins(*f) && takes(*f, owner.polls()));
    // On one channel it need not go anywhere: its owner is heard at once.
    f.guest(1);
    CHECK(f->channel(false, now) == 1 && owner.begins(*f) && calls());
}

// Somebody else, also while the owner compares the colours.
static void strangers() {
    Fresh f;
    Base owner(rng::fill), other(rng::fill);
    CHECK(toRow(*f, owner, kId));
    const pairing::Row row = f->row();
    CHECK(!toRow(*f, other, kId) && other.refusal() == No::Busy && f->row() == row && f->look(now) == Keeper::Look::Row);
    CHECK(add(*f, owner, kId, 3) && talks(*f, owner.pair()));
    CHECK(toRow(*f, other, kId) && f->look(now) == Keeper::Look::None && !f->guest());   // to be a guest
    // A row that ends without Add is shown as a try.
    Fresh g;
    CHECK(toRow(*g, owner, kId));
    now += pairing::kRowMs;
    say(*g, nullptr, 0);
    CHECK(g->look(now) == Keeper::Look::None);   // the row is over
    now += pairing::kAddMoreMs;
    say(*g, nullptr, 0);
    CHECK(g->look(now) == Keeper::Look::Tried);
    now += pairing::kTriedMs + 10;
    say(*g, nullptr, 0);
    CHECK(g->look(now) == Keeper::Look::None && !g->made());
}

// How an owner ends: on the timer's page, and by their own base station.
static void ends() {
    Fresh f;
    const seal::Pair pair = f.paired();
    CHECK(f->setName("Kim"));
    f.store.full = true;
    CHECK(!f->remove() && f->is() == Keeper::Is::Owned && talks(*f, pair));
    f.store.full = false;
    CHECK(f->remove() && f->is() == Keeper::Is::Unowned && f.store.owner.record.empty() && f.store.owner.name.empty() && !*f->owner());
    CHECK(takes(*f, poll()) && f->channel(false, now) == 0 && !talks(*f, pair));
    // With them the guest.
    f.paired(), f.guest();
    CHECK(f->remove() && !f->guest() && !f->paired() && f.store.owner.record.empty());
    Station own(f.paired());
    f.start();
    // Its own base station ends it: gone from the storage at once, or not at
    // all; the pair still says so, also a second time, and then it is over.
    CHECK(f->setName("Kim") && own.begins(*f));
    f.store.full = true;
    CHECK(!f->leave(now) && takes(*f, own.polls()) && !f.store.owner.record.empty());
    f.store.full = false;
    CHECK(f->leave(now) && f.store.owner.record.empty() && f.store.owner.name.empty());
    for (int i = 0; i < 3; ++i) {
        CHECK(takes(*f, own.polls()) && f->leave(now) && !f->setName("Bo"));
        const Bytes q = poll();   // any packet
        uint8_t out[sx::kMaxPayload], in[sx::kMaxPayload];
        size_t n = f->close(q.data(), q.size(), out, sizeof out);
        CHECK(own.end.open(out, n, in, &n) == seal::Base::Got::Packet);
        now += 1500, f->send(now, out, sizeof out);
    }
    CHECK(f->is() == Keeper::Is::Owned && f.store.owner.name.empty());
    now += pairing::kLeaveMs, say(*f, nullptr, 0), now += 20;
    CHECK(f->is() == Keeper::Is::Unowned && !*f->owner() && !f->leave(now) && takes(*f, poll()));
    // Somebody new meanwhile is its owner, and no guest.
    Station gone(f.paired());
    now += pairing::kUnseenMs;
    CHECK(gone.begins(*f) && f->leave(now));
    Base b(rng::fill);
    now -= pairing::kEveryMs;
    CHECK(toRow(*f, b, kId));
    CHECK(add(*f, b, kId, 1) && f->is() == Keeper::Is::Owned && !f->guest() && talks(*f, b.pair()));
    now += pairing::kLeaveMs, say(*f, nullptr, 0), now += 20;
    CHECK(f->is() == Keeper::Is::Owned && talks(*f, b.pair()));
}

// Its owner moves it to another of the pairs' channels: nothing else of the
// pair changes, nor does a session end.
static void moved() {
    Fresh f;
    CHECK(!f->move(2));   // nobody's
    Station own(f.paired());
    const uint8_t from = f->channel(false, now), to = (uint8_t)(from % 3 + 1);
    CHECK(f->setName("Kim") && own.begins(*f));
    for (uint8_t c : {(uint8_t)0, (uint8_t)pairing::kChannels, (uint8_t)255}) CHECK(!f->move(c));
    const Bytes was = f.store.owner.record;
    f.store.full = true;
    CHECK(!f->move(to) && f->channel(false, now) == from && f.store.owner.record == was);
    f.store.full = false;
    int writes = f.store.writes;
    CHECK(f->move(from) && f.store.writes == writes);
    CHECK(f->move(to) && f->move(to) && f.store.writes == writes + 1 && f->channel(false, now) == to && takes(*f, own.polls()));
    CHECK(!strcmp(f->owner(), "Kim") && f->channel(true, now) == 0);
    f.start();
    CHECK(f->channel(false, now) == to && !strcmp(f->owner(), "Kim") && own.begins(*f));
    // Not while there is a guest, nor once the pair is over.
    f.guest();
    CHECK(!f->move(from));
    f->endGuest(now);
    CHECK(f->channel(false, now) == to && f->move(from));
    CHECK(f->leave(now) && !f->move(to) && f.store.owner.record.empty());
}

// A poll it missed, recorded by somebody, is worth nothing after a silence,
// whatever they play to it meanwhile.
static void recorded() {
    for (bool hellos : {false, true}) {
        Fresh f;
        Station s(f.paired());
        const Bytes h = s.hello();
        CHECK(s.takes(say(*f, h.data(), h.size())) == seal::Base::Got::Session);
        for (int i = 0; i < 20; ++i, now += pairing::kSessionMs - 1000) CHECK(takes(*f, s.polls()));
        now -= pairing::kSessionMs - 1000;
        const Bytes missed = s.polls();
        {
            Fresh g;   // in time it counts: the base station may send it no sooner
            Station t(g.paired());
            CHECK(t.begins(*g) && takes(*g, t.polls()));
        }
        for (int i = 0; i < 6; ++i) {
            now += pairing::kSessionMs / 6 + 1;
            if (hellos) say(*f, h.data(), h.size());
        }
        CHECK(!takes(*f, missed));
        // Its base station is asked for a hello, and goes on.
        const Bytes q = s.polls();
        CHECK(s.takes(say(*f, q.data(), q.size())) == seal::Base::Got::Ask && s.begins(*f) && takes(*f, s.polls()));
        CHECK(!takes(*f, missed));
    }
    // In update mode the session stays: its fast part has none to start.
    Fresh f;
    Station s(f.paired());
    CHECK(s.begins(*f) && takes(*f, s.polls()));
    now += 60000;
    const Bytes q = s.polls();
    uint8_t out[sx::kMaxPayload];
    size_t m;
    CHECK(f->open(q.data(), q.size(), out, &m, with(No::Trial, true), now) == Keeper::Got::Packet);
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
    openToAll();
    onlyItsOwner();
    visits();
    strangers();
    ends();
    moved();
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
