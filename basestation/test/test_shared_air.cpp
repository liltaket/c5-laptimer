// Several base stations and timers on one channel: both ends' own link code
// over a simulated air where packets that overlap are lost to whoever hears
// both. Every command is carried out once or told as failed, every pass comes
// once, and all links stay up. The rest is the ring of turns by itself.
#include <algorithm>
#include <map>
#include <memory>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include "base_link.h"
#include "../../firmware/src/keeper.h"
#include "../../firmware/src/mode_record.h"
#include "../../firmware/test/fake_lap_flash.h"

static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;
static uint32_t seed = 88172645u;
static uint32_t rnd() {
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed;
}
static void randomBytes(uint8_t* o, size_t n) {
    while (n--) *o++ = (uint8_t)(rnd() >> 13);
}

struct Timer {
    gate::Station station;
    seal::Timer sealed{gate::kDefaultNet};
    gate::State state;
    std::map<uint8_t, int> done;   // seat changes carried out, by their mark
    FakeFlash flash{32};
    laps::Store store;             // its saved laps
    FakeFlash modesFlash{14};
    laps::Store modes;             // and power modes
    gate::SavedPage page;
    unsigned asked = 0;
    std::vector<uint32_t> polls;   // when each was answered
    Timer(uint16_t boot, const seal::Pair& p) : station(gate::kDefaultNet, boot) {
        sealed.pair(p, randomBytes);
        state.slotsCurrent = true;
    }
    Bytes hears(const Bytes& air, uint32_t now) {
        uint8_t plain[sx::kMaxPayload], out[sx::kMaxPayload], over[sx::kMaxPayload];
        size_t n = 0;
        switch (sealed.open(air.data(), air.size(), plain, &n)) {
        case seal::Timer::Got::Answer: return Bytes(plain, plain + n);
        case seal::Timer::Got::Packet: break;
        default: station.overhear(air.data(), air.size(), now); return Bytes();
        }
        lorapkt::Packet pkt;
        gate::Poll q;
        if (!lorapkt::decode(plain, n, pkt) || !gate::decodePoll(pkt, q)) return Bytes();
        state.nowMs = now;
        state.givesSaved = store.ready();
        state.savedAt = (uint8_t)(store.newest() ? store.newest() : 255);
        state.givesModes = modes.ready();
        state.saved = nullptr;
        polls.push_back(now);
        if (station.accept(q)) {
            if (q.cmd == gate::kCmdSetSlot && q.argLen == 7) ++done[q.args[3]];
            page = gate::SavedPage();
            if (gate::savedArgs(q, &page.before)) {
                ++asked;
                laps::Store& from = q.cmd == gate::kCmdGetModes ? modes : store;
                page.area = from.area();
                page.count = (uint8_t)from.run(page.before, page.records, gate::kSavedPerReply, &page.first);
                state.saved = &page;
            }
            if (station.answers(q, state)) station.done(q);
        }
        n = station.reply(q, state, 0, out, sizeof out);
        n = sealed.close(out, n, over, sizeof over);
        return Bytes(over, over + n);
    }
};

struct Pair {
    base::Link link;
    FakeFlash flash{8};
    base::LapCopy copy;
    FakeFlash modesFlash{4};
    base::LapCopy modes;
    std::unique_ptr<Timer> timer;
    int base;
    bool off = false;                      // the timer is switched off
    std::map<uint32_t, uint32_t> passes;   // made and not here yet
    uint32_t read = 0, twice = 0;
    bool waits = false;                    // a command
    uint8_t mark = 0;
    uint32_t atMs = 0, doneMs = 0, failed = 0;
    unsigned wrong = 0;                    // told as failed, though carried out: the link takes that back
};

struct Air {
    struct Packet {
        Bytes data;
        uint32_t from, to;
        int sender;   // a base station, or 100 + the pair of a timer
        int pair;
    };
    unsigned loss;
    bool hidden;   // no base station hears another set, the timers hear all
    uint32_t now = 1000;
    std::vector<std::unique_ptr<Pair>> pairs;
    std::vector<std::unique_ptr<base::Turns>> turns;
    std::vector<uint32_t> starts;   // each base station's
    std::vector<int> sending;
    std::vector<Packet> packets;
    // What came of it.
    std::vector<uint32_t> laps, cmds;
    unsigned failed = 0, neither = 0, twice = 0;
    double upMs = 0, downMs = 0;

    Air(int bases, int timers, unsigned lossPct, bool hide = false, uint32_t spreadMs = 8000) : loss(lossPct), hidden(hide) {
        for (int b = 0; b < bases; ++b) {
            turns.emplace_back(new base::Turns);
            turns.back()->seed(rnd());
            starts.push_back(now + rnd() % spreadMs);
            sending.push_back(0);
            for (int t = 0; t < timers; ++t) {
                seal::Pair key;
                key.net = (uint16_t)rnd();
                randomBytes(key.key, sizeof key.key);
                pairs.emplace_back(new Pair);
                Pair& p = *pairs.back();
                p.base = b;
                p.timer.reset(new Timer((uint16_t)(1000 * pairs.size()), key));
                p.link.setRun(rnd() | 1);
                p.link.share(*turns.back());
                p.link.pair(key, randomBytes);
            }
        }
    }
    bool hears(int who, int whom) const {
        if (who == whom || who >= 100) return who != whom;
        return !hidden || (whom >= 100 && pairs[(size_t)whom - 100]->base == who);
    }
    bool arrives(const Packet& p, int who) {
        for (const Packet& q : packets) {
            if (&q == &p || q.from >= p.to || q.to <= p.from) continue;
            if (q.sender == who || hears(who, q.sender)) return false;
        }
        return rnd() % 100 >= loss;
    }
    void send(const Bytes& d, int sender, int pair, uint32_t after) {
        packets.push_back({d, now + after, now + after + air::airtimeUs(air::kModulation, d.size()) / 1000 + 1, sender, pair});
    }
    void step() {
        ++now;
        for (size_t i = 0; i < packets.size(); ++i) {
            if (packets[i].to != now) continue;
            const Packet p = packets[i];
            for (size_t k = 0; k < pairs.size(); ++k) {
                if (p.sender == 100 + (int)k || pairs[k]->off || !arrives(packets[i], 100 + (int)k)) continue;
                const Bytes r = pairs[k]->timer->hears(p.data, now);
                if (!r.empty()) send(r, 100 + (int)k, (int)k, 8);
            }
            if (p.sender < 100) {
                pairs[(size_t)p.pair]->link.sendDone(true, now);
                sending[(size_t)p.sender] = 0;
            }
            for (size_t b = 0; b < turns.size(); ++b) {
                if (now < starts[b] || !hears((int)b, p.sender) || !arrives(packets[i], (int)b)) continue;
                for (auto& q : pairs)
                    if (q->base == (int)b) q->link.received(p.data.data(), p.data.size(), -70, 9, now);
            }
        }
        packets.erase(std::remove_if(packets.begin(), packets.end(), [&](const Packet& p) { return now > p.to + 600; }), packets.end());
        for (size_t k = 0; k < pairs.size(); ++k) {
            Pair& p = *pairs[k];
            const size_t b = (size_t)p.base;
            if (now < starts[b] || sending[b]) continue;
            uint8_t out[sx::kMaxPayload];
            const size_t n = p.link.poll(now, out, sizeof out);
            if (!n) continue;
            sending[b] = 1;
            send(Bytes(out, out + n), p.base, (int)k, 1 + rnd() % 3);
        }
        for (auto& p : pairs) collect(*p);
    }
    void collect(Pair& p) {
        while (p.read < p.link.passCount()) {
            const auto i = p.passes.find(p.link.pass(++p.read)->ms);
            if (i == p.passes.end()) {
                ++p.twice;
                continue;
            }
            laps.push_back(now - i->second);
            p.passes.erase(i);
        }
        if (!p.waits) return;
        const int times = p.timer->done[p.mark];
        if (times && !p.doneMs) p.doneMs = now;
        if (p.link.waits(gate::kCmdSetSlot)) return;
        p.waits = false;
        const bool told = p.link.failedCommands() != p.failed;
        p.wrong += times && told;
        neither += !times && !told;
        twice += times > 1;
        failed += !times;
        cmds.push_back(times ? p.doneMs - p.atMs : UINT32_MAX);
    }
    void run(uint32_t ms) {
        for (const uint32_t end = now + ms; now < end;) step();
    }
    // Until every timer has answered its base station: ms after the last one started, or 0.
    uint32_t linked(uint32_t withinMs) {
        for (const uint32_t end = now + withinMs; now < end;) {
            step();
            bool all = true;
            for (auto& p : pairs) all &= p->off || p->link.boot() != 0;
            const uint32_t last = *std::max_element(starts.begin(), starts.end());
            if (all) return now > last ? now - last : 1;
        }
        return 0;
    }
    // A round on every timer: a pass each 4 s, and a command each 8 s from every base station.
    void round(uint32_t ms) {
        for (auto& p : pairs) p->timer->state.race = gate::kRaceRunning;
        run(6000);
        for (auto& p : pairs) p->timer->asked = 0;   // from when its base station knows of the round
        laps.clear();
        for (const uint32_t end = now + ms; now < end;) {
            step();
            for (auto& q : pairs) {
                Pair& p = *q;
                if (p.off) continue;
                ++(p.link.linkUp(now) ? upMs : downMs);
                if (rnd() % 4000 == 0) {
                    p.timer->station.addPass(0, now, 900);
                    p.passes[now] = now;
                }
                const auto own = std::count_if(pairs.begin(), pairs.end(), [&](const std::unique_ptr<Pair>& o) { return o->base == p.base; });
                if (p.waits || rnd() % (8000 * (unsigned)own)) continue;
                p.mark = (uint8_t)(p.mark % 250 + 1);
                p.timer->done[p.mark] = 0;
                const uint8_t a[7] = {0, 1, 0x1A, p.mark, 0x84, 0x03, 255};
                p.failed = p.link.failedCommands();
                CHECK(p.link.command(gate::kCmdSetSlot, a, sizeof a, now, true));
                p.waits = true, p.atMs = now, p.doneMs = 0;
            }
        }
        run(60000);   // the last ones come through
    }
    static double at(std::vector<uint32_t> v, double part) {
        std::sort(v.begin(), v.end());
        return v.empty() ? 0 : v[std::min(v.size() - 1, (size_t)(part * (double)v.size()))] / 1000.;
    }
    void never() {   // what holds on any air
        CHECK(!neither && !twice);
        for (auto& p : pairs) CHECK(p->passes.empty() && !p->twice && !p->link.lostPasses() && !p->waits && p->wrong == p->link.lateCommands());
    }
    void print(const char* what) {
        printf("  %-34s laps %.1f s, 95 %% %.1f s; commands 95 %% %.1f s, %u of %zu failed; links down %.2f %%\n", what, at(laps, .5),
               at(laps, .95), at(cmds, .95), failed, cmds.size(), 100 * downMs / (upMs + downMs));
    }
};

// The goals for sharing a channel, each over many minutes of the simulated air.
static void testRounds() {
    seed = 88172645u;   // the same air whatever ran before
    {
        Air a(2, 1, 10);
        CHECK(a.linked(60000));
        a.round(1500000);
        a.never();
        a.print("2 sets, 10 % lost");
        CHECK(a.cmds.size() > 300 && a.failed * 200 <= a.cmds.size() && a.at(a.cmds, .95) <= 3);
    }
    {
        Air a(4, 1, 10);
        CHECK(a.linked(120000));
        a.round(1000000);
        a.never();
        a.print("4 sets, 10 % lost");
        CHECK(a.failed * 100 <= a.cmds.size() && a.at(a.cmds, .95) <= 6 && a.downMs < .01 * a.upMs);
    }
    {
        Air a(2, 3, 0);
        CHECK(a.linked(120000));
        a.round(500000);
        a.never();
        a.print("2 sets with 3 timers each");
        CHECK(!a.failed && a.at(a.laps, .95) <= 5 && a.downMs == 0);
    }
    {
        Air a(1, 4, 10);
        CHECK(a.linked(60000));
        a.round(500000);
        a.never();
        a.print("1 base station, 4 timers, 10 %");
        CHECK(!a.failed && a.at(a.laps, .95) <= 6);
    }
    {
        Air a(2, 1, 0, true);
        CHECK(a.linked(120000));
        a.round(1000000);
        a.never();
        a.print("2 sets that do not hear each other");
        CHECK(a.failed * 50 <= a.cmds.size() && a.at(a.cmds, .95) <= 5);
    }
    {
        Air a(1, 1, 25);
        CHECK(a.linked(60000));
        a.round(1000000);
        a.never();
        a.print("alone, 25 % lost");
        CHECK(a.failed * 100 <= a.cmds.size());
    }
}

static void mode(Timer& t, unsigned n) {
    while (n--) {
        modes::Now now;
        now.mode = modes::Mode::Awake;
        CHECK(t.modes.write(modes::record(laps::Kind::Battery, 7, t.modes.newest(), now)) == laps::Store::Wrote::Yes);
    }
}
static bool same(Pair& p) {
    const uint16_t area = p.timer->modes.area();
    return p.modes.newest(area) == p.timer->modes.newest() && p.modes.whole(area);
}

// The laps and the power modes saved on the timers are read while nobody flies. With the same air
// once without them: the polls come as often, so a pass waits no longer for
// one, and a pass takes the place of a page. In a round nothing of it is sent.
static void testSaved(int bases, unsigned loss) {
    std::vector<uint32_t> gaps[2];
    double waits[2];
    uint32_t readMs = 0;
    for (int saved : {0, 1}) {
        seed = 4711 + (uint32_t)bases;
        Air a(bases, 1, loss);
        unsigned area = 100;
        for (auto& p : a.pairs) {
            CHECK(p->copy.begin(p->flash, 1) && p->modes.begin(p->modesFlash, 1));
            if (!saved) continue;
            p->link.keepLaps(p->copy);
            CHECK(p->timer->store.begin(p->timer->flash, ++area));
            while (p->timer->store.wantsErase(4)) p->timer->store.eraseOne();
            for (uint32_t i = 1; i <= 600; ++i) p->timer->store.write(laps::passRecord(7, (uint16_t)i, 1, i * 4000, 900, 5658));
            p->link.keepModes(p->modes);
            CHECK(p->timer->modes.begin(p->timer->modesFlash, 1000 + area));
            while (p->timer->modes.wantsErase(2)) p->timer->modes.eraseOne();
            mode(*p->timer, 150);
        }
        CHECK(a.linked(120000));
        auto tick = [&](uint32_t ms) {
            for (const uint32_t end = a.now + ms; a.now < end;) {
                a.step();
                if (a.now % 100 == 0)
                    for (auto& p : a.pairs) p->copy.tick(a.now, !p->link.busy(a.now)), p->modes.tick(a.now, !p->link.busy(a.now));
            }
        };
        tick(70000);   // idle by then
        const uint32_t from = a.now;
        for (auto& p : a.pairs) p->timer->polls.clear();
        for (; a.now - from < 1200000; tick(1000)) {
            bool all = saved;
            for (auto& p : a.pairs) all = all && p->copy.laps(p->timer->store.area()) == 600 && same(*p);
            if (all && !readMs) readMs = a.now - from;
        }
        double sum = 0, squares = 0;
        for (auto& p : a.pairs)
            for (size_t i = 1; i < p->timer->polls.size(); ++i) {
                const uint32_t gap = p->timer->polls[i] - p->timer->polls[i - 1];
                gaps[saved].push_back(gap);
                sum += gap, squares += (double)gap * gap;
            }
        waits[saved] = squares / sum / 2;   // of a pass at any moment, for the next poll
        for (auto& p : a.pairs) {
            CHECK(p->link.linkUp(a.now) && (!saved || (p->copy.whole(p->timer->store.area()) && same(*p))));
            if (saved) mode(*p->timer, 5);
            for (uint32_t i = 1; saved && i <= 40; ++i) p->timer->store.write(laps::passRecord(7, (uint16_t)(600 + i), 1, i * 4000, 900, 5658));
        }
        a.round(200000);   // with new ones to read, but not now
        a.never();
        for (auto& p : a.pairs) CHECK(!p->timer->asked);
        for (auto& p : a.pairs) p->timer->state.race = gate::kRaceStopped;
        tick(500000);
        for (auto& p : a.pairs) CHECK(!saved || (p->timer->asked && p->copy.laps(p->timer->store.area()) == 640 && p->copy.whole(p->timer->store.area()) && same(*p)));
    }
    printf("  %d sets, %2u %% lost, saved laps: a pass waits %.2f s for a poll (95 %% of the gaps under %.1f s), without %.2f s (%.1f s); 600 laps and 150 power modes each in %.0f s\n",
           bases, loss, waits[1] / 1000, Air::at(gaps[1], .95), waits[0] / 1000, Air::at(gaps[0], .95), readMs / 1000.);
    CHECK(readMs && waits[1] < waits[0] * 1.1 + 20);
}

// Newcomers get in among sets that are busy, also where nothing is ever lost.
static void testJoining() {
    for (int bases : {2, 3, 4}) {
        uint32_t longest = 0;
        for (int k = 0; k < 12; ++k) {
            Air a(bases, 1, 0);
            for (auto& p : a.pairs) p->timer->state.race = gate::kRaceRunning;
            const uint32_t took = a.linked(90000);
            CHECK(took);
            longest = std::max(longest, took);
        }
        printf("  %d sets started within 8 s: all linked within %.0f s\n", bases, longest / 1000.);
    }
}

// One of a base station's timers, not the one in use, is switched off, and the
// others are served as quickly as if it were not held at all: what they hear of
// it is no set out of range.
static void testOneSwitchedOff() {
    constexpr int kTimes = 3;
    for (int timers : {2, 3, 4}) {
        double half[2] = {}, most[2] = {};
        for (int k = 0; k < kTimes; ++k)
            for (int held : {0, 1}) {
                seed = 1234 + 77 * (uint32_t)k;
                Air a(1, timers - 1 + held, 0);
                CHECK(a.linked(60000));
                if (held) a.pairs.back()->off = true, a.pairs.back()->link.offEvery(base::kBesideGapMs);   // as crew.cpp does
                a.run(60000);
                a.round(1000000);
                a.never();
                CHECK(a.downMs == 0);
                half[held] += a.at(a.laps, .5) / kTimes, most[held] += a.at(a.laps, .95) / kTimes;
            }
        printf("  %d timers, one switched off: laps %.2f s, 95 %% %.2f s; without it %.2f s, %.2f s\n", timers, half[1], most[1], half[0], most[0]);
        CHECK(half[1] <= 1.1 * half[0] && most[1] <= 1.15 * most[0]);   // the slowest few vary by chance
    }
}

// The ring by itself. Asked every millisecond, as the link does: when net may
// start, or 0 if not within ms.
static uint32_t turn(base::Turns& t, uint16_t net, uint32_t from, uint32_t ms) {
    for (uint32_t now = from; now < from + ms; ++now)
        if (t.mine(net, now)) return now;
    return 0;
}

static void testRing() {
    using base::Turns;
    // Alone and answered it goes on at once, however long.
    Turns t;
    t.replyWait(300);
    uint32_t now = 1000;
    for (int i = 0; i < 100; ++i) {
        CHECK(t.mine(20, now));
        t.sent(20, now);
        now += 250;
        t.ended(20, true, now);
        now += 30;
    }
    // A poll lost: the next at once, and only once it is answered a guest has a turn.
    CHECK(t.mine(20, now));
    t.sent(20, now);
    t.ended(20, false, now += 400);
    now += 30;
    CHECK(t.mine(20, now));
    t.sent(20, now);
    t.ended(20, true, now += 250);
    CHECK(turn(t, 20, now + 1, 1000) == now + Turns::kGuestSlotMs);
    now += Turns::kGuestSlotMs;
    t.sent(20, now);
    t.ended(20, true, now += 250);
    CHECK(turn(t, 20, now + 1, 1000) == now + 1);   // the guest's next is not due yet

    // Two sets that hear each other: after 20's answer it is 40's turn, and
    // 20's again only if 40 lets it go by.
    t.heard(40, true, now += 200);
    t.heard(40, false, now += 230);
    CHECK(turn(t, 20, now + 1, 1000) == now + 1);
    t.sent(20, now + 1);
    t.ended(20, true, now += 250);
    CHECK(t.others(now) == 1);
    CHECK(turn(t, 20, now + 1, 1000) >= now + Turns::kSlotMs);
    // One that is gone is forgotten after a while, and this one alone again.
    now += Turns::kThereMs;
    CHECK(t.others(now) == 0);
    t.sent(20, now);
    t.ended(20, true, now += 250);
    CHECK(turn(t, 20, now + 1, 1000) == now + 1);
}

// A base station that has no timer of its own keeps quiet while timers answer
// another one's search, or its pairing, on the channel everybody shares.
static void testBesideAPairing() {
    const struct { uint8_t type, rooms; uint32_t quietMs; size_t len = 9; } cases[] = {
        {lorapkt::kTypePairFind, pairing::kAnswers, pairing::kAnswers * pairing::kAnswerMs},
        {lorapkt::kTypePairFind, 255, pairing::kAnswers * pairing::kAnswerMs},   // no more than there can be
        {lorapkt::kTypePairFind, 0, 0, 0},   // says nothing of rooms
        {lorapkt::kTypePairStart, 0, 200},
        {lorapkt::kTypePairAdd, 0, 200},
        {lorapkt::kTypePairHere, 0, 0},
    };
    for (const auto& c : cases) {
        base::Link link;
        uint8_t out[sx::kMaxPayload], packet[sx::kMaxPayload];
        uint32_t now = 1000;
        CHECK(link.poll(now, out, sizeof out));
        link.sendDone(true, now += 100);
        // Nobody answers, and the next poll is due when the packet comes.
        for (const uint32_t end = now + 400; now < end; ++now) CHECK(!link.poll(now, out, sizeof out));
        now += 2 * base::kSearchGapMs;
        const uint8_t body[9] = {c.rooms};
        link.received(packet, lorapkt::encode(c.type, 0, body, c.len, packet, sizeof packet), -60, 9, now);
        const uint32_t heard = now;
        while (!link.poll(now, out, sizeof out) && now - heard < 5000) ++now;
        CHECK(now - heard >= c.quietMs);
        CHECK(now - heard <= c.quietMs + 200);
    }
}

// A timer that has a guest listens on its owner's channel for kCallMs now and then.
// Its owner, who hears nothing, begins a packet in it whenever it comes.
static void testCallingWithAGuest() {
    seal::Pair p;
    randomBytes(p.key, sizeof p.key);
    p.net = 0x1234;
    base::Link link;
    link.pair(p, randomBytes);
    uint8_t out[sx::kMaxPayload];
    uint32_t now = 1000, before = 0, longest = 0;
    for (unsigned polls = 0; polls < 400; ++now) {
        const size_t n = link.poll(now, out, sizeof out);
        if (!n) continue;
        const uint32_t onAir = air::airtimeUs(air::kModulation, n) / 1000 + 1;
        if (++polls > base::kAskInTurn + 1 && now - before > longest) longest = now - before;
        before = now;
        link.sendDone(true, now += onAir);
    }
    CHECK(longest > 0 && longest <= pairing::kCallMs);
}

// One base station changes between its own timers. Each has heard the polls to
// the one before, and counts them: that is nobody out of range.
static void testChangingTimers() {
    using base::Turns;
    Turns t;
    uint32_t now = 100000;
    t.replyWait(200);
    auto use = [&](uint16_t net, unsigned hears) {
        for (int i = 0; i < 3; ++i) {
            now = turn(t, net, now + 1, 1000);
            t.sent(net, now);
            t.ended(net, true, now += 250);
            t.told(net, hears);
        }
    };
    auto paceKept = [&](uint16_t net) { return turn(t, net, now + 1, 1000) == now + 1; };
    use(20, 0);
    CHECK(t.places(now) == 0 && paceKept(20));
    uint16_t before = 20;
    for (uint16_t net : {30, 40, 20, 30}) {
        t.forget(before);
        use(net, 1);
        CHECK(t.places(now) == 0 && paceKept(net));
        before = net;
    }
    // Later it is somebody else that the timer hears.
    now += Turns::kLeftMs;
    use(30, 1);
    CHECK(t.places(now) == 1 && !paceKept(30));
    // On another channel nobody has heard the one before.
    t.forget(30);
    t.tune(2481400, now);
    use(40, 1);
    CHECK(t.places(now) == 1);
}

// A timer of its own that does not answer is heard by the others all the same:
// that is nobody out of range either.
static void testOneSilent() {
    using base::Turns;
    Turns t;
    uint32_t now = 100000;
    t.replyWait(200);
    auto ask = [&](uint16_t net, bool answers) {
        now = turn(t, net, now + 1, 1000);
        CHECK(now);
        t.sent(net, now);
        t.ended(net, answers, now += answers ? 250 : 400);
        if (answers) t.told(net, 1);
    };
    ask(20, true);
    ask(40, false);
    unsigned known = 0, atOnce = 0;
    for (int i = 0; i < 100; ++i) {
        ask(20, true);
        known += t.places(now) == 0;
        const uint32_t answered = now;
        ask(40, false);
        atOnce += now - answered == 401 && turn(t, 20, now + 1, 1000) == now + 1;
    }
    CHECK(known == 100 && atOnce == 100);
    // Nor after a look for it on another channel.
    t.tune(2482000, now);
    ask(40, false);
    t.tune(0, now);
    ask(20, true);
    CHECK(t.places(now) == 0);
    // Somebody else out of range still counts.
    ask(20, true);
    t.told(20, 2);
    CHECK(t.places(now) == 1);
    // And it does once the silent one has not been asked for long.
    for (const uint32_t end = now + Turns::kLeftMs; now < end;) ask(20, true);
    CHECK(t.places(now) == 1);
}

// Another set's timer that is off has no place, or its turns would go by unused;
// but its base station is about.
static void testGreeted() {
    using base::Turns;
    Turns t;
    uint32_t now = 100000;
    t.replyWait(200);
    const auto ask = [&](bool answers, bool hello = false) {
        now = turn(t, 20, now + 1, 3000);
        CHECK(now);
        t.sent(20, now, hello);
        t.ended(20, answers, now += answers ? 250 : 400);
        if (answers) t.told(20, 1);
    };
    ask(true);
    CHECK(t.places(now) == 1);   // one that only its timer hears
    for (int i = 0; i < 5; ++i) {
        t.heard(40, true, now += 300, true);
        CHECK(t.others(now) == 0 && !t.alone(now) && t.places(now) == 0);
        ask(true);
        CHECK(turn(t, 20, now + 1, 1000) == now + 1);
    }
    // It answers its greeting: from then on it has a turn.
    t.heard(40, true, now += 300, true);
    t.heard(40, false, now += 200);
    CHECK(t.others(now) == 1);
    ask(true);
    CHECK(turn(t, 20, now + 1, 1000) >= now + Turns::kSlotMs);
    // Nothing more of it: its place goes, but it is no unknown one out of range.
    const uint32_t last = now;
    while (now - last < Turns::kThereMs + 1000) ask(true);
    CHECK(t.others(now) == 0 && t.places(now) == 0 && !t.alone(now));
    while (now - last < Turns::kKnownMs) ask(true);
    CHECK(t.places(now) == 1);
    // One's own has none while it is greeted either, and has one again with its answer.
    CHECK(t.ownBeside(99, now));
    ask(false, true);
    CHECK(!t.ownBeside(99, now));
    ask(true);
    CHECK(t.ownBeside(99, now));
}

// Two base stations that ask timers which are off, from the same moment on:
// they do not go on in step, neither ever hearing the other.
static void testInStep() {
    using base::Turns;
    uint32_t most = 0;
    for (uint32_t k = 0; k < 50; ++k) {
        struct Side {
            Turns t;
            uint32_t from = 0, waits = 0;   // its poll
            uint16_t net = 0;
            bool met = false;
        } side[2];
        for (Side& s : side) s.t.seed(rnd()), s.t.replyWait(300), s.t.tune(2482600, 1000);
        uint32_t now = 1000;
        for (; now < 60000 && !side[0].t.others(now) && !side[1].t.others(now); ++now) {
            for (unsigned i = 0; i < 2; ++i) {
                Side &s = side[i], &o = side[!i];
                if (s.net) {
                    s.met |= o.net && now < o.from + 137 && now < s.from + 137;
                    if (now == s.from + 137 && !s.met && !(o.net && now < o.from + 137)) o.t.heard(s.net, true, now);
                    if (now == s.from + 437) s.t.ended(s.net, false, now), s.net = 0;
                    continue;
                }
                for (uint16_t n = 0; n < 4 && !s.net; ++n) {
                    const uint16_t net = (uint16_t)(100 + 10 * n + i);
                    if (s.t.mine(net, now)) s.net = net, s.from = now, s.met = false, s.t.sent(net, now);
                }
            }
        }
        most = std::max(most, now - 1000);
    }
    printf("  two that ask in vain, from the same moment on: one hears the other within %u ms\n", most);
    CHECK(most < 20000);
}

// Sets that hear each other and somebody flies at all of them: polls that meet
// once do not go on meeting.
static void testMeeting(unsigned sets, unsigned timers, uint32_t within) {
    using base::Turns;
    struct Packet {
        uint32_t from, to;
        uint16_t net;
        bool asks, spoiled;
    };
    std::vector<uint32_t> took;
    for (int k = 0; k < 200; ++k) {
        struct Side {
            Turns t;
            uint32_t first, over = 0, answered = 0;   // when it begins; and its poll is given up
            uint16_t net = 0;
        };
        std::vector<Side> sides(sets);
        const auto netOf = [&](unsigned i, unsigned n) { return (uint16_t)(100 * (n + 1) + 10 * i); };
        uint32_t now = 1000;
        for (Side& s : sides) s.t.seed(rnd()), s.t.replyWait(200), s.t.tune(2482600, now);
        for (unsigned round = 0; round < 2; ++round)   // each has a place, and all know it
            for (unsigned at = 0; at < sets * timers; ++at) {
                const uint16_t net = netOf(at % sets, at / sets);
                for (unsigned i = 0; i < sets; ++i) i == at % sets ? sides[i].t.sent(net, now) : sides[i].t.heard(net, true, now + 137);
                now += 250;
                for (unsigned i = 0; i < sets; ++i) i == at % sets ? sides[i].t.ended(net, true, now) : sides[i].t.heard(net, false, now);
            }
        const uint32_t met = now + 1;
        for (Side& s : sides) s.first = met + rnd() % 60;
        std::vector<Packet> air;
        const auto send = [&](uint16_t net, bool asks, uint32_t ms) {
            Packet p = {now, now + ms, net, asks, false};
            for (Packet& o : air)
                if (o.to > now) o.spoiled = p.spoiled = true;
            air.push_back(p);
        };
        const auto left = [&] { return std::any_of(sides.begin(), sides.end(), [](const Side& s) { return !s.answered; }); };
        for (++now; left() && now < met + 120000; ++now) {
            for (size_t p = 0; p < air.size();) {
                const Packet got = air[p];
                if (got.to != now) {
                    ++p;
                    continue;
                }
                air.erase(air.begin() + (long)p);
                if (got.spoiled) continue;
                for (Side& s : sides) {
                    if (got.net != s.net) s.t.heard(got.net, got.asks, now);
                    else if (!got.asks) s.t.ended(s.net, true, now), s.net = 0, s.answered = now;
                }
                if (got.asks) send(got.net, false, 100);
            }
            for (unsigned i = 0; i < sets; ++i) {
                Side& s = sides[i];
                if (s.net && now == s.over) s.t.ended(s.net, false, now), s.net = 0;
                for (unsigned n = 0; n < timers && !s.net; ++n) {
                    if (s.over ? !s.t.mine(netOf(i, n), now) : now < s.first) continue;
                    s.net = netOf(i, n), s.over = now + 137 + 200;
                    s.t.sent(s.net, now);
                    send(s.net, true, 137);
                }
            }
        }
        took.push_back(now - met);
    }
    std::sort(took.begin(), took.end());
    printf("  %u sets of %u whose polls met: all are answered within %u ms, half of the times %u\n", sets, timers, took.back(), took[took.size() / 2]);
    CHECK(took.back() <= within);
}

// Whose the packets are that somebody else's set hears: a search for timers
// from before pairing speaks on their net, and is still no set.
static void testWhose() {
    uint8_t out[sx::kMaxPayload];
    gate::Poll q;
    gate::askOlder(q);
    CHECK(gate::netOnAir(out, gate::encodePoll(q, 0, out, sizeof out)) == 0);
    q.cmdSeq = 1;   // a set from before pairing, which reads the seats
    CHECK(gate::netOnAir(out, gate::encodePoll(q, 0, out, sizeof out)) == gate::kDefaultNet);
    q.net = 0x1234, q.cmdSeq = 0;   // nobody sends that
    CHECK(gate::netOnAir(out, gate::encodePoll(q, 0, out, sizeof out)) == 0x1234);
    out[2] = lorapkt::kTypePairFind;
    CHECK(gate::netOnAir(out, 25) == 0);
}

int main() {
    testWhose();
    testChangingTimers();
    testOneSilent();
    testOneSwitchedOff();
    testCallingWithAGuest();
    testBesideAPairing();
    testRing();
    testInStep();
    testMeeting(2, 1, 12000);
    testMeeting(2, 3, 12000);
    testMeeting(3, 1, 12000);
    testMeeting(3, 3, 12000);
    testGreeted();
    testJoining();
    testSaved(1, 0);
    testSaved(2, 10);
    testSaved(4, 10);
    testRounds();
    printf("shared air: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
