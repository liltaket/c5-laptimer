// Pairing as a person does it, through /api/pair: the base station's side
// (common/pairs.cpp, common/base_link.cpp) and the timer's (firmware/src/
// keeper.cpp, gate_link.cpp) whole, with what each stores, over a simulated
// air with channels, losses and other sets. Either end may start again at any
// moment, and they still find each other or can be paired anew.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../../firmware/src/keeper.h"
#include "base_link.h"
#include "pairs.h"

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

using pairing::Slot;
struct TimerStore : pairing::Store {
    struct Place {
        Bytes record;
        std::string name;
        bool kept = false;
        pairing::Keeper::Stored stored() const { return {record.data(), record.size(), name.c_str(), kept}; }
    } places[pairing::kSlots];
    Bytes& record = places[0].record;
    std::string& owner = places[0].name;
    Place& guest = places[1];
    bool full = false;
    bool save(Slot s, const uint8_t* r, size_t n) override {
        if (full) return false;
        places[(int)s] = Place();
        places[(int)s].record.assign(r, r + n);
        return true;
    }
    bool saveName(Slot s, const char* name) override { return full ? false : (places[(int)s].name = name, true); }
    bool keep() override { return full ? false : (places[0].kept = true); }
    bool erase(Slot s) override { return full ? false : (places[(int)s] = Place(), true); }
};
struct BaseStore : base::Pairs::Keep {
    using Pairs = base::Pairs;
    Bytes places[Pairs::kPlaces];
    Bytes &pair = places[0], &pending = places[Pairs::kPending];
    std::string owner;
    uint8_t use = 0xFF;
    bool full = false;
    size_t load(unsigned at, uint8_t (&out)[Pairs::kStored]) override {
        const size_t n = places[at].size();
        if (n) memcpy(out, places[at].data(), n < sizeof out ? n : sizeof out);
        return n;
    }
    bool save(unsigned at, const uint8_t* r, size_t n) override { return full ? false : (places[at].assign(r, r + n), true); }
    uint8_t loadUse() override { return use; }
    bool saveUse(uint8_t at) override { return full ? false : (use = at, true); }
    void loadOwner(char (&name)[pairing::kOwnerBytes + 1]) override { snprintf(name, sizeof name, "%s", owner.c_str()); }
    bool saveOwner(const char* name) override { return full ? false : (owner = name, true); }
};
// The same pair at both ends.
static bool same(const Bytes& base, const Bytes& timer) {
    return base.size() == base::Pairs::kStored && !timer.empty() && !memcmp(base.data(), timer.data(), timer.size());
}

struct Timer {   // as lora.cpp has it
    uint32_t id;
    uint16_t boot;
    TimerStore store;
    std::unique_ptr<gate::Station> station;
    std::unique_ptr<pairing::Keeper> keeper;
    gate::State state;
    std::map<uint8_t, int> done;
    pairing::No no = pairing::No::None;
    bool updating = false;
    uint32_t khz = 0, deafUntil = 0;
    explicit Timer(uint32_t i) : id(i), boot((uint16_t)(i * 100)) { start(0); }
    void start(uint32_t now) {
        station.reset(new gate::Station(gate::kDefaultNet, ++boot));
        keeper.reset(new pairing::Keeper(id, gate::kDefaultNet, random, store));
        // nowMs goes on over a start here: no exchange waits for it.
        keeper->begin(store.places[0].stored(), store.places[1].stored());
        state.slotsCurrent = true;
        deafUntil = now + 300;
        khz = pairing::khz(keeper->channel(updating, now));
    }
    // What it says at once; tick() has the rest.
    Bytes hears(const Bytes& air, uint32_t now) {
        uint8_t plain[sx::kMaxPayload], out[sx::kMaxPayload], over[sx::kMaxPayload];
        size_t m;
        const pairing::Keeper::Got got = keeper->open(air.data(), air.size(), plain, &m, no, updating, now);
        if (got == pairing::Keeper::Got::Send) return Bytes(plain, plain + m);
        lorapkt::Packet pkt;
        gate::Poll q;
        if (got == pairing::Keeper::Got::Nothing || !lorapkt::decode(plain, m, pkt) || !gate::decodePoll(pkt, q) || q.net != station->net())
            return Bytes();
        if (got == pairing::Keeper::Got::Call && !(q.cmd == gate::kCmdTake && keeper->takeBack())) {
            const uint8_t round = no == pairing::No::Round ? gate::kRaceRunning : gate::kRaceStopped;
            size_t n = gate::encodeLent(q.net, boot, round, keeper->borrower(), 0, out, sizeof out);
            n = keeper->close(out, n, over, sizeof over);
            return Bytes(over, over + n);
        }
        state.nowMs = now;
        if (station->accept(q)) {
            bool carried = true;
            if (q.cmd == gate::kCmdSetSlot && q.argLen == 7) ++done[q.args[3]];
            if (q.cmd == gate::kCmdUnpair) {
                carried = no != pairing::No::Round && !updating && keeper->leave(now);
            }
            if (q.cmd == gate::kCmdOwner) carried = keeper->setName(std::string((const char*)q.args, q.argLen).c_str());
            if (carried) station->done(q);
        }
        size_t n = station->reply(q, state, 0, out, sizeof out);
        n = keeper->close(out, n, over, sizeof over);
        return Bytes(over, over + n);
    }
    Bytes tick(uint32_t now, bool sending) {
        if (sending) return Bytes();
        uint8_t out[sx::kMaxPayload];
        const size_t n = keeper->send(now, out, sizeof out);
        if (!n && !keeper->waits()) khz = pairing::khz(keeper->channel(updating, now));
        return Bytes(out, out + n);
    }
};

struct Set {   // a base station, as its main.cpp has it
    std::unique_ptr<base::Link> link;
    std::unique_ptr<base::Pairs> pairs;
    BaseStore store;
    uint32_t khz = pairing::khz(0);
    const char* hold = nullptr;
    bool fast = false, sending = false;
    explicit Set(uint32_t now) { start(now); }
    void start(uint32_t now) {
        link.reset(new base::Link);
        link->setRun(rnd() | 1);
        pairs.reset(new base::Pairs(*link, random, store));
        pairs->begin(now);
        sending = false;
    }
};

struct World {
    struct Packet {
        Bytes data;
        uint32_t from, to, khz;
        int sender;   // set index, 100 + timer index, or -1
        bool ofPairs = false, spoiled = false;
    };
    std::vector<std::unique_ptr<Set>> sets;
    std::vector<Timer*> timers;
    std::vector<Packet> air;
    uint32_t now = 20000;   // a timer's own start counts as an exchange
    unsigned lossPct = 0;
    std::map<uint32_t, uint32_t> busy;   // somebody else's packets: a channel, every so many ms
    Set& add() { return sets.emplace_back(new Set(now)), *sets.back(); }
    void send(const Bytes& d, int sender, uint32_t khz, bool ofPairs, uint32_t after) {
        if (d.empty()) return;
        Packet p{d, now + after, now + after + air::airtimeUs(air::kModulation, d.size()) / 1000 + 1, khz, sender, ofPairs};
        for (Packet& o : air)
            if (o.khz == khz && o.to > p.from && o.from < p.to) o.spoiled = p.spoiled = true;
        air.push_back(p);
    }
    bool lost() { return lossPct && rnd() % 100 < lossPct; }
    bool onAir(int sender) const {
        for (const Packet& p : air)
            if (p.sender == sender) return true;
        return false;
    }
    void step() {
        ++now;
        for (auto& b : busy)
            if (now % b.second == 0) send(Bytes{lorapkt::kMagic, 2, lorapkt::kTypeGatePoll, 0, 0, 4, 1, 2, 3, 4}, -1, b.first, false, 0);
        for (size_t i = 0; i < air.size();) {
            if (now < air[i].to) {
                ++i;
                continue;
            }
            Packet p = air[i];
            air.erase(air.begin() + i);
            if (p.sender >= 0 && p.sender < 100) {
                Set& s = *sets[p.sender];
                s.sending = false;
                if (p.ofPairs) s.pairs->sendDone(now);
                else s.link->sendDone(true, now);
            }
            if (p.spoiled) continue;
            for (size_t k = 0; k < sets.size(); ++k) {
                Set& s = *sets[k];
                if (p.sender == (int)k || s.khz != p.khz || s.sending || lost()) continue;
                if (!s.pairs->received(p.data.data(), p.data.size(), -60, now)) s.link->received(p.data.data(), p.data.size(), -60, 9, now);
            }
            for (size_t k = 0; k < timers.size(); ++k) {
                Timer& t = *timers[k];
                if (p.sender == 100 + (int)k || t.khz != p.khz || now < t.deafUntil || onAir(100 + (int)k) || lost()) continue;
                send(t.hears(p.data, now), 100 + (int)k, t.khz, false, 8);
            }
        }
        for (size_t k = 0; k < sets.size(); ++k) {
            Set& s = *sets[k];
            if (s.sending) continue;
            s.khz = s.pairs->khz(s.fast, s.fast, s.fast, now);
            if (s.fast || s.pairs->closed()) continue;
            uint8_t out[sx::kMaxPayload];
            size_t n = s.pairs->poll(now, out, sizeof out);
            const bool ofPairs = n;
            if (!n && !s.pairs->active()) n = s.link->poll(now, out, sizeof out);
            if (n) s.sending = true, send(Bytes(out, out + n), (int)k, s.khz, ofPairs, 0);
        }
        for (size_t k = 0; k < timers.size(); ++k)
            if (now >= timers[k]->deafUntil) send(timers[k]->tick(now, onAir(100 + (int)k)), 100 + (int)k, timers[k]->khz, false, 0);
    }
    void run(uint32_t ms) {
        for (uint32_t end = now + ms; now < end;) step();
    }
    std::string get(Set& s) { return api(s, "GET", "", 200); }
    std::string api(Set& s, const char* method, const std::string& form, int want) {
        static char out[4096];
        size_t len = 0;
        const int status = s.pairs->api(method, form.c_str(), s.hold, now, out, sizeof out, &len);
        std::string r(out, len);
        CHECK(status == want && len);
        if (status != want) printf("  %s %s: %d %s\n", method, form.c_str(), status, r.c_str());
        // Nothing of a key, in hex or as bytes.
        for (const Bytes& b : s.store.places)
            for (size_t i = 8; i + 4 < b.size() && i + 4 < pairing::kRecordBytes; ++i) {
                char hex[9];
                snprintf(hex, sizeof hex, "%02X%02X%02X%02X", b[i], b[i + 1], b[i + 2], b[i + 3]);
                CHECK(r.find(hex) == std::string::npos);
            }
        return r;
    }
    void post(Set& s, const std::string& form, int want = 200) { api(s, "POST", form, want); }
    bool until(Set& s, const char* text, uint32_t ms) {
        for (uint32_t end = now + ms; now < end;) {
            if (get(s).find(text) != std::string::npos) return true;
            run(100);
        }
        return false;
    }
    bool linked(Set& s, Timer& t, uint32_t ms) {
        for (uint32_t end = now + ms; now < end; step())
            if (s.link->boot() == t.boot && s.link->linkUp(now)) return true;
        return false;
    }
    bool carries(Set& s, Timer& t, uint8_t mark) {
        const uint8_t a[7] = {0, 1, 0x1A, mark, 0x84, 0x03, 255};
        const int before = t.done[mark];
        CHECK(s.link->command(gate::kCmdSetSlot, a, sizeof a, now, true));
        run(6000);
        return t.done[mark] == before + 1;
    }
    bool pair(Set& s, Timer& t) {
        char id[40];
        snprintf(id, sizeof id, "{\"id\":\"%08lX\",\"rssi\"", (unsigned long)t.id);
        post(s, "do=find");
        if (!until(s, id, 20000)) return printf("not found: %s\n", get(s).c_str()), false;
        snprintf(id, sizeof id, "do=blink&id=%08lX", (unsigned long)t.id);
        post(s, id);
        if (!until(s, "\"step\":\"row\"", 16000)) return printf("no row: %s\n", get(s).c_str()), false;
        char row[pairing::kRowText];
        pairing::text(t.keeper->row(), row);
        CHECK(get(s).find(std::string("\"row\":") + row) != std::string::npos && t.keeper->look(now) == pairing::Keeper::Look::Row);
        post(s, "do=add");
        return until(s, "\"step\":\"added\"", 40000);
    }
    // Opened on its page, and paired with that one.
    bool lend(Timer& t, Set& to) {
        t.keeper->openUp(now);
        if (!pair(to, t)) return false;
        CHECK(get(to).find("\"borrowed\":true") != std::string::npos);   // before the timer has said so
        return linked(to, t, 20000) && t.keeper->lent();
    }
};
static bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

// What a base station stores of a timer that is not there.
static Bytes stored(uint32_t id) {
    pairing::Record gone;
    gone.id = id, gone.channel = 1;
    random(gone.pair.key, sizeof gone.pair.key);
    uint8_t raw[pairing::kRecordBytes];
    pairing::write(gone, raw);
    Bytes b(raw, raw + sizeof raw);
    b.resize(base::Pairs::kStored);
    return b;
}

// Found, compared, added, linked, forgotten.
static void whole(unsigned loss) {
    Timer t(7), other(8);
    World w;
    w.timers = {&t, &other};
    w.lossPct = loss;
    Set& s = w.add();
    CHECK(has(w.get(s), "\"state\":\"unpaired\",\"id\":null,\"khz\":2482000,\"owner\":\"\",\"pending\":null,\"damaged\":0,\"step\":\"idle\",\"why\":null,\"timers\":[],\"found\":[],\"row\":null"));
    w.timers = {&t};
    CHECK(w.linked(s, t, 20000));   // unpaired, as before
    w.timers = {&t, &other};
    CHECK(w.pair(s, t));
    CHECK(has(w.get(s), "\"state\":\"paired\",\"id\":\"00000007\"") && t.keeper->is() == pairing::Keeper::Is::Owned);
    CHECK(has(w.get(s), "\"timers\":[{\"id\":\"00000007\",\"name\":\"\",\"use\":true,\"borrowed\":false,\"kept\":false,\"owner\":\"\",\"lent\":null}]"));
    CHECK(s.store.pending.empty() && same(s.store.pair, t.store.record) && s.store.use == 0);
    CHECK(w.linked(s, t, 20000) && s.khz != 2482000 && t.khz == s.khz);
    int carried = 0;
    for (uint8_t i = 0; i < 10; ++i) carried += w.carries(s, t, (uint8_t)(10 + i));
    CHECK(carried >= (loss ? 9 : 10) && other.done.empty() && other.keeper->is() == pairing::Keeper::Is::Unowned);
    // Not while something speaks against it.
    s.hold = "a race is on";
    for (const char* f : {"do=find", "do=blink&id=00000008", "do=forget", "do=take", "do=use&id=00000007"}) w.post(s, f, 400);
    s.hold = nullptr;
    for (const char* f : {"do=add", "do=blink", "do=blink&id=8", "do=blink&id=0000000G", "", "do=x", "do=owner", "do=owner&name=a\"b", "do=unlock", "do=use", "do=use&id=00000008",
                          "do=forget&alone=1&id=00000008"}) w.post(s, f, 400);
    CHECK(has(w.api(s, "POST", "do=blink&id=00000007", 400), "this base station has it already"));
    w.post(s, "do=use&id=00000007");   // it is
    CHECK(s.link->linkUp(w.now) || loss);
    // The owner's name reaches the timer, also after a start of either end.
    w.post(s, "do=owner&name=Kim");
    for (uint32_t end = w.now + 30000; w.now < end && t.store.owner != "Kim";) w.step();
    CHECK(t.store.owner == "Kim" && has(w.get(s), "\"owner\":\"Kim\"") && other.store.owner.empty());
    t.store.owner = "?";
    t.start(w.now), s.start(w.now);
    for (uint32_t end = w.now + 60000; w.now < end && t.store.owner != "Kim";) w.step();
    CHECK(t.store.owner == "Kim" && has(w.get(s), "\"owner\":\"Kim\""));
    CHECK(w.linked(s, t, 20000));
    // In a round at the timer only: not forgotten, and said so.
    t.no = pairing::No::Round;
    w.post(s, "do=forget");
    CHECK(has(w.get(s), "\"step\":\"forgetting\""));
    CHECK(w.until(s, "it may still hold the pair", 10000) && has(w.get(s), "\"state\":\"paired\""));
    t.no = pairing::No::None;
    for (int i = 0; i < 4 && has(w.get(s), "\"state\":\"paired\""); ++i) w.post(s, "do=forget"), w.run(pairing::kLeaveMs + 1000);
    CHECK(has(w.get(s), "\"state\":\"unpaired\"") && s.store.pair.empty());
    CHECK(t.keeper->is() == pairing::Keeper::Is::Unowned && t.store.record.empty());
    w.timers = {&t};
    CHECK(w.linked(s, t, 20000) && s.khz == 2482000);
}

// The colours differ: Cancel takes the timer's row away, and the next try
// does not have to wait for the old one.
static void tryAgain() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& s = w.add();
    for (int i = 0; i < 3; ++i) {
        w.post(s, "do=blink&id=00000007");
        CHECK(w.until(s, "\"step\":\"row\"", 11000));
        w.run(pairing::kTurnMs + i * 2000);   // while it listens to the channels
        CHECK(t.keeper->look(w.now) == pairing::Keeper::Look::Row);
        w.post(s, "do=cancel");
        w.run(500);
        CHECK(t.keeper->look(w.now) == pairing::Keeper::Look::Tried && has(w.get(s), "\"step\":\"idle\"") && !s.pairs->active());
    }
    CHECK(w.pair(s, t) && w.linked(s, t, 20000));
}

// Forget reaches a timer in update mode: it is not done, and the base station
// keeps the only key.
static void inUpdateMode() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& s = w.add();
    CHECK(w.pair(s, t) && w.linked(s, t, 20000));
    t.updating = true;
    CHECK(w.linked(s, t, 20000));
    w.run(5000);
    w.post(s, "do=forget");
    CHECK(w.until(s, "\"step\":\"failed\"", 12000));
    CHECK(has(w.get(s), "\"state\":\"paired\"") && !s.store.pair.empty());
    CHECK(t.keeper->is() == pairing::Keeper::Is::Owned && !t.store.record.empty());
    // Its storage refuses: the same.
    t.updating = false;
    w.run(20000);
    t.store.full = true;
    w.post(s, "do=forget");
    CHECK(w.until(s, "it may still hold the pair", 12000) && !s.store.pair.empty() && !t.store.record.empty());
    t.store.full = false;
    w.post(s, "do=forget");
    CHECK(w.until(s, "\"state\":\"unpaired\"", 10000) && t.store.record.empty());
}

// Somebody keeps the two apart, records what the base station says and plays
// it to the timer one by one, each as late as its session allows: few polls
// and not for long, as it soon says nothing but hello.
static void playedLater() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& s = w.add();
    CHECK(w.pair(s, t) && w.linked(s, t, 20000));
    w.run(5000);
    w.timers.clear();
    std::vector<Bytes> said;
    for (uint32_t end = w.now + 300000, last = 0; w.now < end; w.step())
        for (const World::Packet& p : w.air)
            if (p.sender == 0 && p.from > last) said.push_back(p.data), last = p.from;
    CHECK(said.size() > 100);
    uint32_t at = w.now - 300000 + 1000;
    unsigned taken = 0;
    for (const Bytes& d : said) {
        if (d[2] == lorapkt::kTypeHello) continue;
        uint8_t out[sx::kMaxPayload];
        size_t n;
        if (t.keeper->open(d.data(), d.size(), out, &n, pairing::No::None, false, at) != pairing::Keeper::Got::Packet) break;
        ++taken, at += pairing::kSessionMs - 100;
    }
    printf("  polls recorded and played one by one: %u taken, the last %lu s late\n", taken, (unsigned long)((at - (w.now - 300000)) / 1000));
    CHECK(taken >= 1 && taken <= base::kSilentPolls + 1);
}

// The quietest of a pair's own channels, never everybody's.
static void quietest() {
    std::map<uint32_t, int> chosen;
    for (int i = 0; i < 30; ++i) {
        Timer t(7);
        World w;
        w.timers = {&t};
        Set& s = w.add();
        if (i < 15) w.busy = {{pairing::khz(1), 2300}, {pairing::khz(3), 700}};
        CHECK(w.pair(s, t));
        w.run(500);
        CHECK(s.khz == t.khz && s.khz != pairing::khz(0));
        if (i < 15) CHECK(s.khz == pairing::khz(2));
        else ++chosen[s.khz];
    }
    CHECK(chosen.size() == 3);   // all quiet: shared out
}

// Either end starts again at any moment of Add: they are paired in the end,
// or the timer never was and can be paired anew.
static void restarts() {
    int again = 0;
    uint32_t worst = 0;
    for (int i = 0; i < 120; ++i) {
        Timer t(7);
        World w;
        w.timers = {&t};
        w.lossPct = i % 4 * 10;
        Set& s = w.add();
        w.post(s, "do=blink&id=00000007");
        if (!w.until(s, "\"step\":\"row\"", 16000)) continue;
        w.post(s, "do=add");
        w.run(rnd() % 14000);
        if (i % 3 != 1) s.start(w.now);
        w.run(rnd() % 600);
        if (i % 3) t.start(w.now);
        const uint32_t from = w.now;
        while (!s.store.pending.empty() && w.now - from < 40000) w.step();
        if (t.keeper->is() == pairing::Keeper::Is::Owned) {
            CHECK(w.linked(s, t, 40000) && same(s.store.pair, t.store.record) && s.store.pending.empty());
            if (w.now - from > worst) worst = w.now - from;
        } else {
            ++again;
            // Kept, should the timer have it all the same, and in the way of no new try.
            CHECK(has(w.get(s), "\"state\":\"unpaired\"") && t.store.record.empty());
            w.run(45000);   // the row is gone, and the base station asks no more
            w.lossPct = 0;
            CHECK(w.pair(s, t) && w.linked(s, t, 20000) && s.store.pending.empty());
        }
    }
    printf("  either end started again during Add: linked within %lu ms, %d of 120 paired anew\n", (unsigned long)worst, again);
}

// A paired set after any start, and a timer that is on everybody's channel
// for an update.
static void finds() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& s = w.add();
    CHECK(w.pair(s, t) && w.linked(s, t, 20000));
    uint32_t worst[3] = {};
    for (int i = 0; i < 60; ++i) {
        w.lossPct = i % 3 * 10;
        w.run(rnd() % 4000);
        t.updating = i % 2;
        t.start(w.now);
        if (i % 5 == 0) s.start(w.now);
        const uint32_t from = w.now;
        CHECK(w.linked(s, t, 60000));
        if (w.now - from > worst[i % 3]) worst[i % 3] = w.now - from;
        CHECK(t.khz == (i % 2 ? 2482000 : s.store.pair[5] == 1 ? 2481400 : s.store.pair[5] == 2 ? 2482600 : 2483200));
    }
    printf("  found on the other channel within %lu, %lu and %lu ms at 0, 10 and 20 %% lost\n", (unsigned long)worst[0],
           (unsigned long)worst[1], (unsigned long)worst[2]);
    // An update's fast mode is on everybody's channel, whatever was before.
    w.lossPct = 0;
    s.fast = true;
    w.run(10);
    CHECK(s.khz == 2482000);
    s.fast = false;
    t.updating = false;
    w.run(20000);
    CHECK(w.linked(s, t, 20000));
}

// Two sets in reach of each other, both paired: each has its own timer, and
// whoever searches sees whose the other is. It changes hands when its owner
// forgets it.
static void neighbours() {
    Timer t(7), u(8);
    World w;
    w.timers = {&t, &u};
    Set &a = w.add(), &b = w.add();
    w.post(a, "do=owner&name=Kim");
    CHECK(w.pair(a, t));
    CHECK(w.pair(b, u));
    CHECK(w.linked(a, t, 20000) && w.linked(b, u, 20000));
    CHECK(w.carries(a, t, 50) && w.carries(b, u, 60) && !t.done.count(60) && !u.done.count(50));
    CHECK(t.store.owner == "Kim");
    const std::string kims = "{\"id\":\"00000007\",\"rssi\":-60,\"state\":\"locked\",\"no\":\"it has an owner: they can open it for you on its own page\",\"owner\":\"Kim\"}";
    w.run(62000);   // a link in use leaves no room for a search
    w.post(b, "do=find");
    CHECK(w.until(b, kims.c_str(), pairing::kFindMs));
    CHECK(w.until(b, "\"step\":\"idle\"", pairing::kFindMs + 1000) && has(w.get(b), kims.c_str()));   // the search ends by itself
    CHECK(w.linked(b, u, 20000) && w.linked(a, t, 5000));
    w.post(b, "do=forget");
    CHECK(w.until(b, "\"state\":\"unpaired\"", 10000));
    w.post(b, "do=blink&id=00000007");
    CHECK(w.until(b, "\"step\":\"failed\"", 17000));
    w.post(a, "do=forget");
    CHECK(w.until(a, "\"state\":\"unpaired\"", 10000));
    CHECK(w.pair(b, t) && w.linked(b, t, 20000));
}

// The timer has stored the pair, but nothing of it comes back, and the owner
// presses Cancel: the key stays here, and the timer is theirs in the end.
static void doneLost() {
    Timer t(7), u(8);
    World w;
    w.timers = {&t, &u};
    Set& s = w.add();
    w.post(s, "do=blink&id=00000007");
    CHECK(w.until(s, "\"step\":\"row\"", 16000));
    w.post(s, "do=add");
    for (uint32_t end = w.now + 15000; w.now < end && t.store.record.empty();) w.step();
    s.pairs->received(nullptr, 0, 0, w.now);
    t.deafUntil = ~0u;   // it stored it, and is off
    for (size_t i = 0; i < w.air.size(); ++i) w.air[i].spoiled = true;
    w.run(2000);
    CHECK(!t.store.record.empty() && has(w.get(s), "\"step\":\"adding\""));
    w.post(s, "do=cancel");
    CHECK(has(w.get(s), "\"pending\":\"00000007\"") && same(s.store.pending, t.store.record));
    CHECK(has(w.api(s, "POST", "do=blink&id=00000008", 400), "add it again or give it up first"));
    w.post(s, "do=find");
    w.run(3000);
    w.post(s, "do=cancel");
    CHECK(same(s.store.pending, t.store.record));
    t.deafUntil = 0;
    w.post(s, "do=add");
    CHECK(w.until(s, "\"step\":\"added\"", 20000) && w.linked(s, t, 20000) && s.store.pending.empty());
    CHECK(same(s.store.pair, t.store.record));
    // Nobody there: it ends by itself, still kept, until given up.
    Set& r = w.add();
    r.store.pending = s.store.pair;
    r.store.pending[1] ^= 1;   // damaged: said, and in nobody's way
    r.start(w.now);
    CHECK(has(w.get(r), "\"pending\":null") && has(w.get(r), "\"step\":\"failed\",\"why\":\"a timer was being added, but its pair cannot be read"));
    r.store.full = true;
    w.post(r, "do=cancel&alone=1", 400);
    r.store.full = false;
    w.post(r, "do=cancel&alone=1");
    CHECK(has(w.get(r), "\"step\":\"idle\"") && r.store.pending.empty());
    r.store.pending = stored(0x99);
    r.start(w.now);
    CHECK(has(w.get(r), "\"step\":\"adding\"") && w.until(r, "\"step\":\"failed\",\"why\":\"the timer did not confirm it\"", 32000));
    CHECK(has(w.get(r), "\"pending\":\"00000099\""));
    w.post(r, "do=cancel&alone=1");
    CHECK(has(w.get(r), "\"pending\":null") && r.store.pending.empty());
}

// Storage that fails or cannot be read.
static void storage() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& s = w.add();
    s.store.full = true;
    w.post(s, "do=blink&id=00000007");
    CHECK(w.until(s, "\"step\":\"row\"", 16000));
    w.post(s, "do=add");
    CHECK(w.until(s, "\"step\":\"failed\",\"why\":\"the base station could not store the pair\"", 12000));
    CHECK(t.keeper->is() == pairing::Keeper::Is::Unowned && has(w.get(s), "\"state\":\"unpaired\""));
    s.store.full = false;
    w.run(pairing::kRowMs + pairing::kAddMoreMs);
    CHECK(w.pair(s, t));
    // The timer's: said while it goes on asking.
    Timer u(9);
    World v;
    v.timers = {&u};
    Set& r = v.add();
    u.store.full = true;
    v.post(r, "do=blink&id=00000009");
    CHECK(v.until(r, "\"step\":\"row\"", 16000));
    v.post(r, "do=add");
    CHECK(v.until(r, "\"step\":\"adding\",\"why\":\"it could not store the pair\"", 20000) && has(v.get(r), "\"state\":\"unpaired\""));
    v.post(r, "do=find", 400);
    v.post(r, "do=cancel&alone=1");
    CHECK(has(v.get(r), "\"step\":\"idle\"") && r.store.pending.empty());
    // A pair that cannot be read: nobody is talked to until it is forgotten.
    for (size_t i = 0; i < pairing::kRecordBytes; i += 5) {
        const Bytes good = s.store.pair;
        s.store.pair[i] ^= 1;
        s.start(w.now);
        w.run(5000);
        CHECK(has(w.get(s), "\"state\":\"damaged\"") && s.pairs->closed() && !s.link->boot());
        s.store.pair = good;
    }
    w.post(s, "do=forget", 400);
    CHECK(has(w.get(s), "\"id\":null") && has(w.get(s), "\"damaged\":1,") && has(w.get(s), "\"timers\":[]"));
    w.post(s, "do=forget&damaged=1");
    CHECK(has(w.get(s), "\"state\":\"unpaired\"") && s.store.pair.empty() && !s.pairs->closed());
    // Another one is not taken for it by itself, but can be, and is after it.
    s.store.places[2] = Bytes(9, 1), s.store.places[4] = stored(0x44), s.store.use = 2;
    s.start(w.now);
    CHECK(has(w.get(s), "\"state\":\"damaged\"") && s.pairs->closed() && has(w.get(s), "{\"id\":\"00000044\",\"name\":\"\",\"use\":false"));
    w.post(s, "do=use&id=00000044");
    CHECK(has(w.get(s), "\"state\":\"paired\",\"id\":\"00000044\"") && !s.pairs->closed() && s.store.use == 4);
    s.store.use = 2, s.start(w.now);
    w.post(s, "do=forget&damaged=1");
    CHECK(has(w.get(s), "\"state\":\"paired\",\"id\":\"00000044\"") && s.store.places[2].empty() && s.store.use == 4);
    s.store.use = 0xFF, s.start(w.now);   // which one is not known: the first
    CHECK(has(w.get(s), "\"id\":\"00000044\",\"khz\""));
}

// Lent on the timer's page, used, and taken back or given back: whichever, it
// ends as its owner's, and nobody else ever has it without that page.
static void loans(unsigned loss) {
    Timer t(7);
    World w;
    w.timers = {&t};
    w.lossPct = loss;
    Set& a = w.add();
    CHECK(w.pair(a, t) && w.linked(a, t, 20000));
    Set& b = w.add();
    w.post(a, "do=owner&name=Kim"), w.post(b, "do=owner&name=Alex");
    for (uint32_t end = w.now + 30000; w.now < end && t.store.owner != "Kim";) w.step();
    uint32_t worstTold = 0, worstTaken = 0;
    for (int i = 0; i < 6; ++i) {
        CHECK(w.linked(a, t, 30000) && !a.link->borrowed());
        w.run(62000);   // its owner's link is idle by then
        t.keeper->openUp(w.now);
        w.post(b, "do=find");
        CHECK(w.until(b, "\"state\":\"borrow\",\"no\":null,\"owner\":\"Kim\"}", 30000));
        CHECK(w.pair(b, t) && t.keeper->lent() && w.linked(b, t, 30000));
        CHECK(has(w.get(b), "\"borrowed\":true,\"kept\":null,\"owner\":\"Kim\",\"lent\":null") && b.link->borrowed());
        CHECK(w.carries(b, t, (uint8_t)(10 + i)) || loss);
        const uint32_t told = w.now;
        CHECK(w.until(a, "\"lent\":{\"to\":", 120000) && !a.link->linkUp(w.now) && !a.link->boot());
        if (w.now - told > worstTold) worstTold = w.now - told;
        CHECK(w.until(a, "\"lent\":{\"to\":\"Alex\",\"round\":false", 60000));
        // Its owner can do nothing with it meanwhile but take it back.
        char out[200];
        size_t len;
        CHECK(a.link->api("POST", "/api/cmd", "cmd=stop", w.now, out, sizeof out, &len) == 400 && strstr(out, "lent"));
        CHECK(has(w.api(a, "POST", "do=forget", 400), "take it back first") && has(w.api(b, "POST", "do=take", 400), "borrowed"));
        t.no = i % 2 ? pairing::No::Round : pairing::No::None;
        if (i % 2) CHECK(w.until(a, "\"round\":true", 120000));
        if (i % 3 == 2) {   // given back
            t.no = pairing::No::None;
            for (int k = 0; k < 4 && has(w.get(b), "\"state\":\"paired\""); ++k) w.post(b, "do=forget"), w.run(pairing::kLeaveMs + 1000);
            if (!w.linked(a, t, 30000)) printf("now %u lent %d khz %u %u silent %u\n a %s\n b %s\n", w.now, t.keeper->lent(), t.khz, a.khz, a.link->silent(), w.get(a).c_str(), w.get(b).c_str());
        } else {
            w.run(rnd() % 12000);
            w.post(a, "do=take");
            CHECK(has(w.get(a), "\"step\":\"taking\""));
            const uint32_t from = w.now;
            CHECK(w.linked(a, t, 60000));
            if (w.now - from > worstTaken) worstTaken = w.now - from;
            CHECK(has(w.get(a), "\"step\":\"idle\""));
            w.post(b, "do=forget&alone=1");
        }
        CHECK(!t.keeper->lent() && t.store.guest.record.empty() && has(w.get(a), "\"lent\":null") && has(w.get(b), "\"state\":\"unpaired\""));
        t.no = pairing::No::None;
        CHECK(w.carries(a, t, (uint8_t)(30 + i)) || loss);
    }
    printf("  lent, %u %% lost: its owner hears of it within %lu ms, has it back within %lu ms\n", loss, (unsigned long)worstTold, (unsigned long)worstTaken);
    // The borrower's radio alone: not once it is taken back, nor after a start.
    CHECK(w.lend(t, b));
    w.post(a, "do=take");
    CHECK(w.linked(a, t, 60000));
    const int before = t.done[99];
    const uint8_t cmd[7] = {0, 1, 0x1A, 99, 0x84, 0x03, 255};
    b.link->command(gate::kCmdSetSlot, cmd, sizeof cmd, w.now, true);
    b.start(w.now);
    w.run(20000);
    CHECK(t.done[99] == before);
    CHECK(!b.link->linkUp(w.now));
    CHECK(a.link->linkUp(w.now));
    CHECK(has(w.get(b), "\"borrowed\":true"));   // it does not know why: the page says it may have been taken back
}

// A timer out of reach, one that cannot store it, and Cancel.
static void takingFails() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& a = w.add();
    CHECK(w.pair(a, t));
    Set& b = w.add();
    CHECK(w.lend(t, b) && w.until(a, "\"lent\":{", 120000));
    t.store.full = true;
    w.post(a, "do=take");
    CHECK(w.until(a, "\"step\":\"failed\",\"why\":\"the timer could not end the loan\"", 62000) && t.keeper->lent());
    w.run(1000);
    t.store.full = false;
    w.post(a, "do=take");
    w.post(a, "do=find", 400);
    w.post(a, "do=cancel");
    CHECK(has(w.get(a), "\"step\":\"idle\"") && !a.link->taking());
    w.run(30000);
    CHECK(t.keeper->lent());
    w.timers.clear();
    w.run(61000);
    w.post(a, "do=take");
    CHECK(w.until(a, "\"step\":\"failed\",\"why\":\"the timer does not answer", 62000));
    CHECK(has(w.get(a), "\"lent\":{\"to\""));   // as it last said
    w.timers = {&t};
    w.run(5000);
    CHECK(t.keeper->lent());   // and is not taken back later
}

// Several timers on one base station: one is in use, and of the others
// nothing is left on the page, also when they are at the same start.
static void several() {
    Timer t(7), u(8);
    World w;
    w.timers = {&t, &u};
    Set& s = w.add();
    CHECK(w.pair(s, t) && w.linked(s, t, 20000) && w.carries(s, t, 40));
    t.boot = u.boot = 500;
    t.start(w.now), u.start(w.now);
    CHECK(w.linked(s, t, 30000));
    w.run(62000);
    CHECK(w.pair(s, u) && w.linked(s, u, 20000) && s.store.use == 1 && t.store.record != u.store.record);
    CHECK(has(w.get(s), "\"id\":\"00000008\"") && has(w.get(s), "{\"id\":\"00000007\",\"name\":\"\",\"use\":false") && has(w.get(s), "{\"id\":\"00000008\",\"name\":\"\",\"use\":true"));
    CHECK(w.carries(s, u, 41) && !t.done.count(41));
    char out[8192];
    size_t len;
    const auto state = [&] { return s.link->api("GET", "/api/state", "", w.now, out, sizeof out, &len), std::string(out, len); };
    for (int i = 0; i < 6; ++i) {
        Timer& next = i % 2 ? u : t;
        w.run(3000);
        CHECK(has(state(), "\"slots\":["));
        w.post(s, i % 2 ? "do=use&id=00000008" : "do=use&id=00000007");
        CHECK(has(state(), "\"timer\":null") && has(state(), "\"slots\":null") && has(state(), "\"race\":null") && !s.link->linkUp(w.now) &&
              !s.link->otaKnown());
        CHECK(w.linked(s, next, 10000) && w.carries(s, next, (uint8_t)(50 + i)));
        if (i != 2) continue;
        s.start(w.now);   // it stays the one in use
        CHECK(w.linked(s, next, 20000));
    }
    w.post(s, "do=forget");
    for (uint32_t end = w.now + 20000; w.now < end && !u.store.record.empty();) w.step();
    w.run(500);
    CHECK(has(w.get(s), "\"id\":\"00000007\",\"khz\"") && !has(w.get(s), "{\"id\":\"00000008\"") && w.linked(s, t, 20000) && s.store.use == 0);
    // Full.
    for (unsigned k = 1; k < base::Pairs::kTimers; ++k) s.store.places[k] = stored(0x100 + k);
    s.start(w.now);
    CHECK(w.linked(s, t, 20000));
    CHECK(has(w.api(s, "POST", "do=blink&id=00000008", 400), "eight timers"));
    std::string all = w.get(s);
    CHECK(has(all, "00000107") && all.size() < 2000);
    w.post(s, "do=forget&alone=1&id=00000103");
    CHECK(w.pair(s, u) && w.linked(s, u, 20000) && s.store.use == 3);
    // Its own, forgotten by the timer: to be paired anew in the same place.
    t.keeper->remove();
    w.post(s, "do=use&id=00000007");
    w.run(62000);
    CHECK(w.pair(s, t) && w.linked(s, t, 20000) && s.store.use == 0 && same(s.store.pair, t.store.record));
}

// What this end calls a timer, and whether its owner is there to stay. Both
// are still said after a start with the timer off.
static void namedAndKept() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& s = w.add();
    w.post(s, "do=name&name=Gate", 400);   // of none
    CHECK(w.pair(s, t) && w.linked(s, t, 20000));
    for (const char* f : {"do=name", "do=name&name=a\"b", "do=name&name=1234567890123456789012345", "do=name&id=00000008&name=Gate", "do=name&id=7&name=Gate"}) w.post(s, f, 400);
    w.post(s, "do=name&id=00000007&name=123456789012345678901234");
    w.post(s, "do=name&name=Grid=1");   // no id
    CHECK(has(w.get(s), "\"name\":\"Grid=1\""));
    w.post(s, "do=name&name=Back field");
    s.store.full = true;
    w.post(s, "do=name&name=Gate", 400);
    s.store.full = false;
    CHECK(has(w.get(s), "\"name\":\"Back field\"") && has(w.get(s), "\"kept\":false"));
    w.run(3000);
    CHECK(t.keeper->keep());
    const uint32_t from = w.now;
    CHECK(w.until(s, "\"kept\":true", 10000));
    printf("  the base station knows that its owner is kept after %lu ms\n", (unsigned long)(w.now - from));
    CHECK(w.linked(s, t, 5000) && w.carries(s, t, 40));
    w.timers.clear();
    s.start(w.now);
    CHECK(has(w.get(s), "\"name\":\"Back field\"") && has(w.get(s), "\"kept\":true"));
    w.timers = {&t};
    t.start(w.now);
    CHECK(w.linked(s, t, 30000));
    w.run(1000);
    CHECK(has(w.get(s), "\"kept\":true"));
    // Paired anew: the name stays, and it is a new owner.
    t.store.places[0] = {};
    t.start(w.now);
    w.run(62000);
    CHECK(w.pair(s, t) && w.linked(s, t, 20000) && has(w.get(s), "\"name\":\"Back field\"") && has(w.get(s), "\"kept\":false"));
}

// Given back and taken back in the list, while another is in use.
static void notInUse(unsigned loss) {
    static const char kListed[] = "{\"id\":\"00000007\",\"name\"";   // among those held, not those found
    Timer t(7), u(8);
    World w;
    w.lossPct = loss;
    w.timers = {&t, &u};
    Set& a = w.add();
    CHECK(w.pair(a, t) && w.linked(a, t, 30000));
    Set& b = w.add();
    CHECK(w.pair(b, u) && w.linked(b, u, 30000));
    w.run(62000);
    CHECK(w.lend(t, b) && b.store.use == 1);
    w.post(b, "do=use&id=00000008");
    CHECK(w.linked(b, u, 30000) && w.until(a, "\"lent\":{", 150000));
    // Given back: the one in use is so again, also stored all the time.
    for (int k = 0; k < 6 && has(w.get(b), kListed); ++k) {
        w.post(b, "do=forget&id=00000007");
        CHECK(has(w.get(b), "\"step\":\"forgetting\"") && b.store.use == 0);
        w.post(b, "do=find", 400);
        for (uint32_t end = w.now + 25000; w.now < end && has(w.get(b), "\"step\":\"forgetting\"");) w.run(100);
        CHECK(has(w.get(b), "\"state\":\"paired\",\"id\":\"00000008\"") && b.store.use == 0);
    }
    CHECK(!has(w.get(b), kListed) && w.linked(b, u, 30000));
    w.run(pairing::kLeaveMs + 1000);
    CHECK(!t.keeper->lent() && w.linked(a, t, 60000));
    // Out of reach: said, and Cancel ends the wait. Either way as it was.
    w.run(62000);
    CHECK(w.lend(t, b));
    w.post(b, "do=use&id=00000008");
    CHECK(w.linked(b, u, 30000));
    w.timers = {&u};
    w.post(b, "do=forget&id=00000007");
    CHECK(w.until(b, "it may still hold the pair", 20000) && has(w.get(b), "\"id\":\"00000008\",\"khz\"") && w.linked(b, u, 30000));
    w.post(b, "do=forget&id=00000007");
    w.post(b, "do=cancel");
    CHECK(has(w.get(b), "\"step\":\"idle\"") && has(w.get(b), "\"id\":\"00000008\",\"khz\"") && has(w.get(b), kListed));
    w.run(20000);
    CHECK(has(w.get(b), kListed) && w.linked(b, u, 30000));
    // Taken back while its owner uses another: it is then the one in use.
    Timer v(9);
    w.timers = {&t, &u, &v};
    CHECK(w.pair(a, v) && w.linked(a, v, 30000) && a.store.use == 1);
    CHECK(has(w.api(b, "POST", "do=take&id=00000007", 400), "borrowed") && has(w.api(a, "POST", "do=take&id=00000008", 400), "not paired"));
    w.post(a, "do=take&id=00000007");
    CHECK(a.store.use == 0 && w.linked(a, t, 60000) && !t.keeper->lent());
}

// The timer's owner is removed on its page while it is lent out by them, and
// the borrower comes to own it: its base station learns that.
static void roles() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& a = w.add();
    CHECK(w.pair(a, t));
    Set& b = w.add();
    CHECK(w.lend(t, b) && has(w.get(b), "\"borrowed\":true"));
    b.store.pair[pairing::kRecordBytes] = 0;   // wrong here: the timer knows better
    b.start(w.now);
    CHECK(!has(w.get(b), "\"borrowed\":true") && w.linked(b, t, 20000) && w.until(b, "\"borrowed\":true", 1000) && b.store.pair[pairing::kRecordBytes] == 1);
    CHECK(t.keeper->remove() && t.keeper->is() == pairing::Keeper::Is::Unowned);
    w.run(20000);
    CHECK(w.pair(b, t) && w.linked(b, t, 20000) && has(w.get(b), "\"borrowed\":false") && t.keeper->is() == pairing::Keeper::Is::Owned && !t.keeper->lent());
}

int main() {
    whole(0);
    whole(10);
    tryAgain();
    inUpdateMode();
    playedLater();
    quietest();
    restarts();
    finds();
    neighbours();
    doneLost();
    storage();
    loans(0);
    loans(15);
    takingFails();
    several();
    namedAndKept();
    notInUse(0);
    notInUse(15);
    roles();
    printf("test_pairs: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
