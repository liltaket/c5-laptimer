// The simulator receiver's radio protocol and its clock (common/elrs_air.cpp,
// common/elrs_follow.cpp): first against the vectors in elrs_vectors/, then
// the follower against transmitters made here from the same functions, with
// losses, crystals that differ, jitter, noise and other people's handsets.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <functional>
#include <string>
#include <vector>

#include "elrs_follow.h"

using elrs::Follower;
using elrs::State;

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint32_t seed = 1;
static uint32_t rnd() {   // xorshift: the same run each time
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed;
}

// ---- the vector files ----

using Words = std::vector<std::string>;
static std::vector<Words> table(const char* name) {
    std::vector<Words> rows;
    std::string path = std::string("test/elrs_vectors/") + name;
    FILE* f = fopen(path.c_str(), "r");
    CHECK(f);
    if (!f) return rows;
    static char line[4096];
    while (fgets(line, sizeof line, f)) {
        Words w;
        for (char* t = strtok(line, " \n"); t; t = strtok(nullptr, " \n")) w.push_back(t);
        if (!w.empty()) rows.push_back(w);
    }
    fclose(f);
    return rows;
}
static void hex(const std::string& s, uint8_t* out, size_t n) {
    CHECK(s.size() == 2 * n);
    for (size_t i = 0; i < n && 2 * i + 1 < s.size(); ++i) out[i] = (uint8_t)strtoul(s.substr(2 * i, 2).c_str(), nullptr, 16);
}
static long num(const std::string& s) { return strtol(s.c_str(), nullptr, 10); }

static void testHops() {
    int uids = 0;
    uint8_t uid[6], hops[elrs::kHops] = {};
    unsigned at = elrs::kHops;
    for (const Words& w : table("hop.txt")) {
        if (w[0] == "#") continue;
        if (w[0] == "uid") {
            CHECK(at == elrs::kHops);
            hex(w[1], uid, 6);
            elrs::Keys k = elrs::keysOf(uid);
            CHECK(k.syncWord == strtoul(w[3].c_str(), nullptr, 16));
            CHECK(k.checkStart == strtoul(w[5].c_str(), nullptr, 16));
            CHECK(k.invertIq == (uid[5] % 2 == 1));
            elrs::hopOrder(k.syncWord, hops);
            at = 0;
            ++uids;
            continue;
        }
        for (const std::string& n : w) {
            CHECK(at < elrs::kHops && hops[at] == num(n));
            ++at;
        }
    }
    CHECK(uids == 3 && at == elrs::kHops);
    CHECK(elrs::channelHz(40) == 2440400000u);
}

static void testSticks() {
    int rows = 0;
    for (const Words& w : table("sticks.txt")) {
        if (w[0] == "#") continue;
        ++rows;
        uint8_t uid[6], p[8];
        hex(w[0], uid, 6);
        hex(w[3], p, 8);
        uint8_t counter = (uint8_t)num(w[1]), mode = (uint8_t)num(w[2]);
        uint16_t start = elrs::keysOf(uid).checkStart;
        CHECK(elrs::typeOf(p) == elrs::kStickPacket && elrs::checked(p, start, counter));
        CHECK(!elrs::checked(p, start, (uint8_t)(counter + 1)));
        uint16_t ch[elrs::kControls];
        for (uint16_t& c : ch) c = 7;   // so what is not in the packet must stay
        elrs::readSticks(p + 1, counter, mode, ch);
        size_t bar = w.size() - elrs::kControls;
        CHECK(w[bar - 1] == "|");
        for (unsigned i = 0; i < elrs::kControls; ++i) CHECK(ch[i] == (w[bar + i] == "-" ? 7 : num(w[bar + i])));
        // Each single wrong bit is found.
        for (int b = 0; b < 64; ++b) {
            p[b / 8] ^= (uint8_t)(1 << b % 8);
            if (elrs::typeOf(p) != elrs::kSyncPacket) CHECK(!elrs::checked(p, start, counter));
            p[b / 8] ^= (uint8_t)(1 << b % 8);
        }
    }
    CHECK(rows == 120);
}

// What a transmitter sends, slot by slot: each packet by itself, then all of
// them to a follower that hears each on its channel.
static void testStream(const char* name, const elrs::Rate& rate, bool coded) {
    uint8_t uid[6] = {}, hops[elrs::kHops];
    elrs::Keys keys;
    unsigned mode = 0, slots = 0, syncs = 0, sticks = 0, afterSync = 0, counted = 0, heard = 0;
    Follower f;
    for (const Words& w : table(name)) {
        if (w[0] == "#") {
            for (size_t i = 0; i + 1 < w.size(); ++i) {
                if (w[i] == "uid") hex(w[i + 1].substr(0, 12), uid, 6);
                if (w[i] == "mode") mode = (unsigned)num(w[i + 1]);
                if (w[i] == "number") CHECK(num(w[i + 1]) == rate.number);
            }
            keys = elrs::keysOf(uid);
            elrs::hopOrder(keys.syncWord, hops);
            f.start(rate, uid, 0);
            continue;
        }
        ++slots;
        uint32_t startUs = (uint32_t)num(w[0]), endUs = startUs + rate.airUs;
        uint8_t counter = (uint8_t)num(w[1]), channel = (uint8_t)num(w[3]);
        unsigned hop = (unsigned)num(w[2]);
        CHECK(startUs == (slots - 1) * rate.slotUs && hop < elrs::kHops && hops[hop] == channel);
        f.tick(startUs);
        if (syncs) CHECK(f.channel() == channel);
        if (w.back() == "silent") {
            CHECK(counter % 128 == 0 && w[4] == "-");
            continue;
        }
        uint8_t p[8];
        hex(w[4], p, 8);
        CHECK(elrs::checked(p, keys.checkStart, counter));
        if (coded) {
            uint8_t air[elrs::kCoded], ours[elrs::kCoded], back[8];
            hex(w[5], air, sizeof air);
            elrs::encodeK1000(p, ours);
            CHECK(!memcmp(air, ours, sizeof air));
            CHECK(elrs::decodeK1000(air, back) == 0 && !memcmp(back, p, 8));
            // One wrong bit in each code word at once, every place in turn.
            for (unsigned bit = 0; bit < 7; ++bit) {
                memcpy(ours, air, sizeof air);
                for (unsigned word = 0; word < 16; ++word) {
                    unsigned b = (bit + word) % 7;
                    ours[2 * b + word / 8] ^= (uint8_t)(1u << word % 8);
                }
                CHECK(elrs::decodeK1000(ours, back) == 16 && !memcmp(back, p, 8));
            }
        }
        elrs::Sync s;
        bool sync = elrs::readSync(p, uid, keys.checkStart, &s);
        CHECK(sync == (w.back() == "sync"));
        if (sync) {
            CHECK(s.hop == hop && s.counter == counter && s.rate == rate.number && s.switches == mode && s.silentEvery == 128);
            ++syncs;
        } else {
            CHECK(elrs::typeOf(p) == elrs::kStickPacket);
            ++sticks;
            if (syncs) ++afterSync;
            if (syncs && hop % elrs::kHopBlock) ++counted;
        }
        if (f.channel() != channel) continue;
        Follower::Heard h = f.packet(p, endUs);
        if (syncs) CHECK(h == (sync ? Follower::Heard::Sync : Follower::Heard::Sticks) && f.counter() == counter);
        if (h == Follower::Heard::Sticks) ++heard;
    }
    CHECK(slots >= 700 && syncs >= 4 && sticks > 600);
    CHECK(f.state() == State::Following && f.switches() == mode && f.silentEvery() == 128 && f.ppm() == 0);
    CHECK(heard == afterSync && f.counts().expected == counted && f.counts().received == counted);
    CHECK(f.counts().syncs == syncs && f.counts().gaps == 0 && f.counts().longestGap <= 2);
}

// The transmitter announces a change, stops for a moment and starts again.
static void testChange(const char* name, uint8_t newRate, uint8_t newMode) {
    const elrs::Rate& rate = elrs::kLora500;
    const uint8_t uid[6] = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC};
    Follower f;
    f.start(rate, uid, 0);
    unsigned syncs = 0, counted = 0, elsewhere = 0, mode = 0, restarts = 0;
    uint32_t nowUs = 0;
    int before = -1;
    for (const Words& w : table(name)) {
        if (w[0] == "#") continue;
        uint32_t startUs = (uint32_t)num(w[0]);
        for (; nowUs < startUs; nowUs += 100) f.tick(nowUs);
        uint8_t counter = (uint8_t)num(w[1]), channel = (uint8_t)num(w[3]), p[8];
        unsigned hop = (unsigned)num(w[2]);
        if (before >= 0 && counter != (uint8_t)(before + 1)) {
            CHECK(counter == 1 && hop == 0 && f.channel() == elrs::kSyncChannel && f.state() != State::Following);
            mode = newMode;
            ++restarts;
        }
        before = counter;
        if (syncs) CHECK(f.channel() == channel);
        if (w.back() == "silent" || f.channel() != channel) continue;
        hex(w[4], p, 8);
        bool sync = w.back() == "sync";
        Follower::Heard h = f.packet(p, startUs + rate.airUs);
        syncs += sync;
        if (!syncs) continue;
        CHECK(h == (sync ? Follower::Heard::Sync : Follower::Heard::Sticks) && f.counter() == counter);
        CHECK(f.state() == State::Following && f.switches() == mode);
        if (sync && hop % 80) {
            ++elsewhere;
            CHECK(f.otherRate() == (newRate == rate.number ? 0 : newRate));
        }
        if (!sync && hop % 80) ++counted;
    }
    CHECK(elsewhere == 3 && f.counts().syncs == syncs && f.counts().timesLost == 0);
    CHECK(f.counts().expected == counted && f.counts().received == counted && f.counts().gaps == 0);
    if (newRate == rate.number) {
        CHECK(restarts == 1 && syncs == 10 && counted > 500 && f.state() == State::Following);
        return;
    }
    for (uint32_t to = nowUs + 12000; nowUs < to; nowUs += 100) f.tick(nowUs);
    CHECK(f.state() == State::OtherRate && f.otherRate() == newRate && f.channel() == elrs::kSyncChannel);
    for (uint32_t to = nowUs + 60000000; nowUs < to; nowUs += 100) f.tick(nowUs);
    CHECK(f.state() == State::OtherRate && f.counts().timesLost == 0);
}

// Every code word with every single wrong bit, on its own.
static void testCoding() {
    for (unsigned v = 0; v < 16; ++v) {
        uint8_t p[8], coded[elrs::kCoded], back[8];
        memset(p, (int)(v | v << 4), sizeof p);
        elrs::encodeK1000(p, coded);
        CHECK(elrs::decodeK1000(coded, back) == 0 && !memcmp(back, p, 8));
        for (unsigned bit = 0; bit < 8 * elrs::kCoded; ++bit) {
            coded[bit / 8] ^= (uint8_t)(1 << bit % 8);
            CHECK(elrs::decodeK1000(coded, back) == 1 && !memcmp(back, p, 8));
            coded[bit / 8] ^= (uint8_t)(1 << bit % 8);
        }
    }
}

// Sync packets that are none of ours, though their check is right.
static void testSyncRefused() {
    const uint8_t uid[6] = {1, 2, 3, 4, 5, 0x46};
    uint16_t start = elrs::keysOf(uid).checkStart;
    uint8_t good[8] = {elrs::kSyncPacket, 80, 9, 29, 2, 5, 0x46, 0};
    elrs::Sync s;
    auto read = [&](unsigned at, uint8_t value) {
        uint8_t p[8];
        memcpy(p, good, 8);
        p[at] = value;
        uint16_t c = elrs::checkOf(p, start, 0);
        p[0] |= (uint8_t)(c >> 8 << 2);
        p[7] = (uint8_t)c;
        return elrs::readSync(p, uid, start, &s);
    };
    CHECK(read(1, 160) && s.hop == 160 && s.counter == 9 && s.silentEvery == 128 && s.switches == 0);
    CHECK(read(4, 0x0F) && s.silentEvery == 2 && s.switches == 1);
    CHECK(read(4, 0x70) && s.silentEvery == 0 && s.switches == 0);
    CHECK(read(6, 0x46 ^ 0x3F));   // model match
    CHECK(read(1, 81) && s.hop == 81 && read(1, 239));   // the extra ones
    CHECK(!read(6, 0x86) && !read(5, 6) && !read(1, 240) && !read(4, 0x80));
}

// ---- a transmitter, and a receiver on its own clock ----

struct Tx {
    const elrs::Rate* rate;
    uint8_t uid[6];
    elrs::Keys keys;
    uint8_t hops[elrs::kHops];
    double atUs = 0;            // the slot's start, on the receiver's clock
    double ppm = 0;
    uint8_t counter = 0, ratio = 1, mode = 0, says = 0, saysMode = 0;
    unsigned hop = 0;
    bool syncs = true, on = true, data = false;   // data: this packet is one
    unsigned regular = 0;       // sync packets sent, which decide the slot of the next
    double syncedUs = -1e9;
    unsigned extra = 0;         // sync packets to come on any channel
    unsigned starts = 0;        // and after a start, on the sync channel
    bool changes = false;       // starts again after the last extra one
    double pauseUs = 12000;     // of a start
    unsigned away = 0;          // slots with nothing sent while both counters go on
    unsigned stands = 0, stood = 0;   // the same, but the hop position stands still, and the slot counter after a second

    Tx(const elrs::Rate& r, uint8_t last = 0xBC) : rate(&r), uid{0x12, 0x34, 0x56, 0x78, 0x9A, last}, says(r.number) {
        keys = elrs::keysOf(uid);
        elrs::hopOrder(keys.syncWord, hops);
    }
    void setUid(const uint8_t* to) {
        memcpy(uid, to, sizeof uid);
        keys = elrs::keysOf(uid);
        elrs::hopOrder(keys.syncWord, hops);
    }
    bool sends() const { return on && !away && !stands && !silent(); }
    bool silent() const { return ratio && counter % (256u >> ratio) == 0; }
    unsigned slotOfHop() const { return counter % rate->slotsPerHop; }
    bool extraSync() const { return !silent() && (slotOfHop() == 1 || slotOfHop() == 2) && (extra || (starts && hop % 80 == 0)); }
    bool regularSync() const {
        return syncs && !silent() && hop % 80 == 0 && atUs - syncedUs > 3000 && slotOfHop() >= regular / 2 % rate->slotsPerHop;
    }
    bool sync() const { return sends() && !data && (extraSync() || regularSync()); }
    void announce(uint8_t rateNumber, uint8_t switchMode) {
        says = rateNumber, saysMode = switchMode, extra = 3, changes = true;
    }
    void packet(uint8_t p[8]) const {
        memset(p, 0, 8);
        if (sync()) {
            const uint8_t s[7] = {elrs::kSyncPacket, (uint8_t)hop, counter, says, (uint8_t)(ratio << 1 | saysMode), uid[4], uid[5]};
            memcpy(p, s, 7);
        } else {
            for (int i = 1; i < 7; ++i) p[i] = (uint8_t)rnd();
            p[0] = data ? elrs::kDataPacket : elrs::kStickPacket;
        }
        check(p);
    }
    void check(uint8_t p[8]) const {
        uint16_t c = elrs::checkOf(p, keys.checkStart, counter);
        p[0] |= (uint8_t)(c >> 8 << 2);
        p[7] = (uint8_t)c;
    }
    void next() {
        bool last = false;
        if (sync()) {
            if (extraSync()) {
                if (extra) last = --extra == 0 && changes;
                else --starts;
            } else {
                ++regular;
            }
            syncedUs = atUs;
        }
        data = false;
        atUs += rate->slotUs * (1 + ppm / 1e6);
        if (stands) {
            --stands;
            if (++stood <= 1000000u / rate->slotUs) ++counter;
            return;
        }
        stood = 0;
        if (away) --away;
        if (slotOfHop() + 1 == rate->slotsPerHop) hop = (hop + 1) % elrs::kHops;
        ++counter;
        if (!last) return;
        changes = false;
        starts = 10;
        if (says == rate->number && saysMode == mode) {   // something else: it goes on in step
            away = 6;
            return;
        }
        atUs += pauseUs;
        counter = 1, hop = 0, mode = saysMode;
        if (says != rate->number) on = false;
    }
    void place(unsigned h, uint8_t c) { hop = h, counter = c; }
};

// The air between them, and what a perfect observer would count.
struct Air {
    Tx& tx;
    Follower f;
    uint32_t baseUs;      // the receiver's clock at tx.atUs 0
    double jitterUs = 0;
    unsigned noise = 0;   // of 100 slots, so many with a packet of noise
    bool answers = false; // the pilot's own receiver has power
    double answerUs = -200;
    std::function<bool(const Tx&)> lost = [](const Tx&) { return false; };

    uint32_t expected = 0, received = 0, open = 0, syncsMissed = 0, wrong = 0, sticks = 0, answered = 0;
    bool synced = false;
    double tickedUs = 0;

    explicit Air(Tx& t, uint32_t base = 0) : tx(t), baseUs(base) { f.start(*t.rate, t.uid, at(t.atUs)); }
    uint32_t at(double us) const { return baseUs + (uint32_t)(int64_t)llround(us); }
    void tickTo(double us) {
        for (; tickedUs + 200 < us; tickedUs += 200) f.tick(at(tickedUs));
        f.tick(at(us));
        tickedUs = us;
    }

    void slot() {
        const elrs::Rate& r = *tx.rate;
        double endUs = tx.atUs + r.airUs * (1 + tx.ppm / 1e6);
        tickTo(tx.atUs);
        uint8_t channel = f.channel(), p[8];
        if (noise && rnd() % 100 < noise) {
            for (uint8_t& b : p) b = (uint8_t)rnd();
            CHECK(f.packet(p, at(tx.atUs + rnd() % (r.airUs - 250))) == Follower::Heard::No);
        }
        bool here = channel == tx.hops[tx.hop];
        if (tx.silent() && answers && here) {
            for (uint8_t& b : p) b = (uint8_t)rnd();
            p[0] = rnd() % 4 ? elrs::kStickPacket : elrs::kDataPacket;
            tx.check(p);
            int ppm = f.ppm();
            if (f.packet(p, at(endUs + answerUs)) != Follower::Heard::No || f.ppm() != ppm) ++wrong;
            ++answered;
        }
        if (tx.sends()) {
            bool sync = tx.sync(), counts = !sync && tx.hop % 80;
            if (counts) ++open;
            tx.packet(p);
            if (here && !lost(tx)) {
                double off = jitterUs ? (rnd() % 2001 / 1000.0 - 1) * jitterUs : 0;
                Follower::Heard h = f.packet(p, at(endUs + off));
                if (h != Follower::Heard::No) {
                    if (f.counter() != tx.counter || (h == Follower::Heard::Sync) != sync) ++wrong;
                    if (h == Follower::Heard::Sticks && f.switches() != tx.mode) ++wrong;
                    if (h == Follower::Heard::Sticks) ++sticks;
                    if (synced) expected += open;
                    else if (counts) ++expected;
                    if (counts) ++received;
                    synced = true;
                    open = 0;
                }
            } else if (sync && synced) {
                ++syncsMissed;
            }
        }
        tickTo(tx.atUs + r.airUs + (r.slotUs - r.airUs) * 0.8);
        tx.next();
    }
    void restartCounts() {
        f.resetCounts();
        expected = received = open = 0;
        synced = false;
    }
    void run(double seconds) {
        for (unsigned n = (unsigned)(seconds * 1e6 / tx.rate->slotUs); n; --n) slot();
    }
    bool countsRight() const { return f.counts().expected == expected && f.counts().received == received && !wrong; }
};

// The transmitter made here sends its sync packets where the vectors do.
static void testTransmitter() {
    for (int coded : {0, 1}) {
        Tx tx(coded ? elrs::kK1000 : elrs::kLora500);
        tx.place(0, 1);
        for (const Words& w : table(coded ? "k1000_wide.txt" : "lora500_wide.txt")) {
            if (w[0] == "#") continue;
            CHECK(tx.counter == num(w[1]) && (long)tx.hop == num(w[2]) && tx.sync() == (w.back() == "sync"));
            CHECK(tx.silent() == (w.back() == "silent"));
            tx.next();
        }
    }
}

static void testStarts() {
    // From any place in the hop order, with any counter, it follows after the
    // next visit to the sync channel, and then misses nothing.
    for (unsigned hop = 0; hop < elrs::kHops; hop += 7) {
        Tx tx(elrs::kLora500);
        tx.place(hop, (uint8_t)(hop * 4 + rnd() % 64 * 4));
        tx.regular = rnd() % 8;
        Air air(tx, rnd());
        air.run(0.7 + 0.65);   // the visit's sync packet may be where a silent slot is
        CHECK(air.f.state() == State::Following);
        air.run(1);
        CHECK(air.f.counts().received > 490 && air.f.counts().expected == air.f.counts().received && air.countsRight());
    }
    for (const elrs::Rate* r : elrs::kRates) {
        Tx tx(*r);
        tx.place(33, 3);
        Air air(tx);
        air.run(20);
        CHECK(air.f.state() == State::Following && air.countsRight() && air.f.counts().gaps == 0);
    }
}

static void testSilentSlots() {
    for (uint8_t ratio = 0; ratio < 8; ++ratio) {
        Tx tx(elrs::kLora500);
        tx.ratio = ratio;
        tx.mode = tx.saysMode = ratio & 1;
        Air air(tx);
        air.run(20);
        CHECK(air.f.state() == State::Following && air.countsRight() && air.received > 4000);
        CHECK(air.f.counts().expected == air.f.counts().received && air.f.counts().gaps == 0);
        CHECK(air.f.silentEvery() == (ratio ? 256 >> ratio : 0) && air.f.switches() == (ratio & 1));
    }
}

static void testLosses() {
    Tx tx(elrs::kLora500);
    Air air(tx);
    air.run(2);
    // Single ones, and as good as every other one.
    for (unsigned percent : {1u, 10u, 50u}) {
        air.lost = [=](const Tx& t) { return !t.sync() && rnd() % 100 < percent; };
        air.run(30);
        CHECK(air.f.state() == State::Following && air.countsRight());
    }
    // So many that it cannot be flown: still not left, with a hop in three heard.
    air.lost = [](const Tx& t) { return !t.sync() && rnd() % 100 < 90; };
    air.run(60);
    CHECK(air.countsRight());
    // Bursts of up to 0.9 s with little between them.
    for (int i = 0; i < 300; ++i) {
        air.lost = [](const Tx&) { return true; };
        air.run(0.02 + rnd() % 880 / 1000.0);
        CHECK(air.f.state() == State::Following);
        air.lost = [](const Tx&) { return rnd() % 5 == 0; };
        air.run(0.4);
    }
    CHECK(air.f.counts().timesLost == 0 && air.f.counts().gaps > 100 && air.wrong == 0);
    // Sync packets lost as well: nothing on their channel counts.
    air.lost = [](const Tx&) { return rnd() % 100 < 30; };
    air.run(60);
    CHECK(air.syncsMissed > 10 && air.countsRight());

    // One burst: one gap of its length and the slot after it.
    for (unsigned burst : {1u, 2u, 3u, 40u, 200u, 480u}) {
        air.lost = [](const Tx&) { return false; };
        air.run(0.5);
        while (tx.hop % 80 != 20) air.slot();
        air.restartCounts();
        air.run(0.02);
        air.lost = [](const Tx&) { return true; };
        for (unsigned i = 0; i < burst; ++i) air.slot();
        air.lost = [](const Tx&) { return false; };
        while (tx.silent()) air.slot();
        air.run(0.05);
        const elrs::Counts& c = air.f.counts();
        CHECK(air.f.state() == State::Following && c.timesLost == 0);
        CHECK(c.longestGap >= burst + 1 && c.longestGap <= burst + 3);
        CHECK(c.gaps == (burst >= 2 ? 1u : c.longestGap > 2 ? 1u : 0u));
        CHECK(air.countsRight() && c.expected - c.received <= burst);
    }
}

// What it takes the crystals' difference for swings by this much with the
// jitter below: 10 us over the longest gap, of a window of 164.
constexpr int kPpmSwing = 10;

static void testClocks() {
    // Minutes with crystals this far apart and packet ends that jitter, a
    // tenth lost, and now and then nearly a second without any.
    for (int ppm : {-100, -50, -20, 0, 20, 50, 100}) {
        Tx tx(elrs::kLora500);
        tx.ppm = ppm;
        Air air(tx, 0xFFFFFFFFu - 90000000u);   // the clock wraps on the way
        air.jitterUs = 8;
        air.run(5);
        CHECK(abs(air.f.ppm() - ppm) <= kPpmSwing);
        for (int minute = 0; minute < 4; ++minute) {
            air.lost = [](const Tx&) { return rnd() % 10 == 0; };
            air.run(59);
            CHECK(abs(air.f.ppm() - ppm) <= kPpmSwing);
            air.lost = [](const Tx&) { return true; };
            air.run(0.95);
            air.lost = [](const Tx&) { return false; };
            air.run(0.05);
            CHECK(air.f.state() == State::Following);
        }
        CHECK(air.f.counts().timesLost == 0 && !air.wrong && air.f.counts().received == air.received);
        CHECK(air.received > 100000);
    }
}

static void testGoneAndBack() {
    // Back after a restart: another place, other counters, another moment.
    for (double away : {0.3, 0.99, 3.0, 45.0}) {
        Tx tx(elrs::kLora500);
        tx.ppm = 40;
        Air air(tx, 0xFFFFFFFFu - 6000000u);
        air.run(5);
        tx.on = false;
        air.run(away);
        if (away > 1) CHECK(air.f.state() == State::Lost && air.f.channel() == elrs::kSyncChannel);
        uint32_t expected = air.f.counts().expected;
        CHECK(expected == air.f.counts().received);   // switched off is no loss
        tx.on = true;
        tx.place(101, 77 * 4 % 256);
        tx.atUs += 777;
        air.run(3.5);
        CHECK(air.f.state() == State::Following && air.f.counts().timesLost == 1 && !air.wrong);
        CHECK(air.f.counts().received > expected + 600);
    }
    // Out of range and back within kKeepUs, armed: no sync packet comes.
    Tx tx(elrs::kLora500);
    tx.ppm = -50;
    Air air(tx);
    air.jitterUs = 5;
    air.run(10);
    tx.syncs = false;
    air.run(5);
    CHECK(air.f.state() == State::Following);
    air.lost = [](const Tx&) { return true; };
    air.run(20);
    CHECK(air.f.state() == State::Lost);
    air.lost = [](const Tx&) { return false; };
    air.run(0.7);
    CHECK(air.f.state() == State::Following && !air.wrong && air.f.counts().timesLost == 1);
}

static void testOthers() {
    // Another binding phrase, and the same one at another protocol version.
    for (int version3 : {0, 1}) {
        Tx tx(elrs::kLora500);
        Air air(tx, rnd());
        if (version3) tx.keys.checkStart ^= 0x0700;
        else tx.uid[4] ^= 0x21, tx.keys = elrs::keysOf(tx.uid);
        CHECK(air.f.state() == State::Nothing);
        air.run(4);
        for (int i = 0; i < 200; ++i) {
            air.run(0.1);
            CHECK(air.f.state() == State::Unmatched);
        }
        CHECK(air.f.counts().received == 0 && air.f.counts().syncs == 0 && air.f.counts().failed > 50);
        tx.on = false;
        air.run(7);
        CHECK(air.f.state() == State::Nothing);
    }
    // Noise alone is nobody.
    Tx tx(elrs::kLora500);
    tx.on = false;
    Air air(tx);
    air.noise = 10;
    for (int i = 0; i < 600; ++i) {
        air.run(0.1);
        CHECK(air.f.state() == State::Nothing);
    }
    CHECK(air.f.counts().failed > 2000);
    // Noise between the packets of a handset that is followed.
    tx.on = true;
    air.run(2);
    air.restartCounts();
    air.run(60);
    CHECK(air.f.state() == State::Following && air.f.counts().received == air.f.counts().expected && !air.wrong);
    CHECK(air.f.counts().received == air.received && air.f.counts().failed > 2000);
}

static void testRateChange() {
    Tx tx(elrs::kLora500);
    Air air(tx, 0xFFFFFFFFu - 5000000u);
    for (int round = 0; round < 40; ++round) {
        air.run(1.4 + round * 0.013);
        CHECK(air.f.state() == State::Following && air.f.otherRate() == 0);
        tx.announce(elrs::kK1000.number, 0);
        // Any one or two of the three sync packets may be missed.
        unsigned which = 1 + (unsigned)round % 6;
        air.lost = [which](const Tx& t) { return t.extra && t.extraSync() && which >> (t.extra - 1) & 1; };
        while (tx.on) air.slot();
        air.lost = [](const Tx&) { return false; };
        CHECK(air.f.counts().syncs > 0);
        air.run(0.03);
        CHECK(air.f.state() == State::OtherRate && air.f.otherRate() == elrs::kK1000.number);
        air.run(round < 2 ? 40 : 1.5);
        CHECK(air.f.state() == State::OtherRate && air.f.counts().timesLost == 0);
        // Back at our rate, where it starts as after any change.
        tx.says = elrs::kLora500.number;
        tx.on = true;
        tx.place(0, 1);
        air.run(0.05);
        CHECK(air.f.state() == State::Following && air.f.otherRate() == 0 && !air.wrong);
    }
    // One it hears for the first time while it changes.
    Tx leaving(elrs::kLora500);
    leaving.says = 99;
    Air late(leaving);
    late.run(1.5);
    CHECK(late.f.state() == State::OtherRate && late.f.otherRate() == 99);
    // Announced, and it stayed after all: no word of it a moment later.
    Tx stays(elrs::kLora500);
    Air still(stays);
    still.run(3);
    stays.syncs = false;
    stays.says = 99, stays.extra = 3;
    still.run(0.1);
    CHECK(still.f.state() == State::Following && still.f.otherRate() == 99);
    still.run(1.1);
    CHECK(still.f.state() == State::Following && still.f.otherRate() == 0 && still.countsRight());
}

// The switch mode changes: found again at once where it starts, or with that
// missed on the next visit to the sync channel.
static void testSwitchChange() {
    for (int missed : {0, 1}) {
        Tx tx(elrs::kLora500);
        Air air(tx);
        for (int round = 0; round < 40; ++round) {
            air.run(1.5 + round * 0.017);
            tx.pauseUs = 8000 + rnd() % 30000;
            tx.announce(elrs::kLora500.number, 1 - tx.mode);
            uint32_t sticks = air.sticks;
            while (tx.changes) air.slot();
            double from = tx.atUs;
            if (missed) air.lost = [from](const Tx& t) { return t.atUs < from + 6000; };
            air.run(missed ? 0.65 : 0.01);
            CHECK(air.f.state() == State::Following && air.sticks > sticks);
            air.lost = [](const Tx&) { return false; };
        }
        CHECK(air.wrong == 0 && air.f.counts().timesLost == 0);
        CHECK(air.f.counts().expected == air.f.counts().received);
    }
}

// Any other change, and a data packet's sync packet: the transmitter goes on
// in step, so it is not left, not for a moment, with packets lost or without.
static void testInStep() {
    Tx tx(elrs::kLora500);
    Air air(tx);
    air.run(2);
    for (int round = 0; round < 90; ++round) {
        while (tx.hop % 80 != 10u + (unsigned)round % 50 || tx.silent()) air.slot();
        if (round % 3 == 0) tx.announce(tx.rate->number, tx.mode), tx.ratio = 1 + (unsigned)round / 3 % 6;
        if (round % 3 == 1) tx.data = true, tx.extra = 1;
        air.run(0.02);
        air.lost = [](const Tx&) { return true; };
        for (int i = 0; i < 12; ++i) {
            CHECK(air.f.channel() == tx.hops[tx.hop]);
            air.slot();
        }
        air.lost = [](const Tx&) { return false; };
        for (int i = 0; i < 400; ++i) {
            air.slot();
            CHECK(air.f.channel() == tx.hops[tx.hop]);
        }
        CHECK(tx.extra == 0 && !air.wrong);
    }
    CHECK(air.f.counts().timesLost == 0);
}

// The pilot's own receiver answers in the silent slots.
static void testAnswers() {
    for (const elrs::Rate* rate : {&elrs::kLora500, &elrs::kK1000})
        for (double endUs : {-200.0, -160.0, -80.0, -20.0, 0.0, 30.0, 100.0}) {
            for (uint8_t ratio : {1, 3, 7}) {
                Tx tx(*rate);
                tx.ratio = ratio;
                tx.ppm = 30;
                Air air(tx);
                air.answers = true;
                air.answerUs = endUs;
                air.run(2);
                CHECK(air.f.state() == State::Following);
                air.lost = [](const Tx&) { return rnd() % 5 == 0; };
                air.run(30);
                CHECK(air.answered > 100 && air.wrong == 0 && air.countsRight());
                CHECK(air.f.silentEvery() == 256 >> ratio && abs(air.f.ppm() - 30) <= 2);
            }
        }
    // No clock is pulled either while it waits for the handset to come back.
    Tx tx(elrs::kLora500);
    Air air(tx);
    air.answers = true;
    air.answerUs = 100;
    air.run(3);
    tx.on = tx.syncs = false;
    air.run(20);
    CHECK(air.f.state() == State::Lost && air.wrong == 0);
}

// After a data packet every other slot is silent for a while, and the pilot's
// receiver answers there just when a stick packet would end. It never gives
// sticks, whichever sync packet is missed.
static void testRaised() {
    enum { HeardAll, MissedRaise, MissedBack, Joined };
    for (const elrs::Rate* rate : {&elrs::kLora500, &elrs::kK1000})
        for (int what : {HeardAll, MissedRaise, MissedBack, Joined})
            for (double endUs : {-150.0, 0.0}) {
                Tx tx(*rate);
                Air air(tx);
                air.answers = true;
                air.answerUs = endUs;
                air.jitterUs = 8;
                if (what == Joined) {
                    tx.ratio = 7;
                    air.run(1);
                } else {
                    air.run(3);
                }
                while (tx.hop % 80 != 5 || tx.silent()) air.slot();
                tx.syncs = false;   // so that no regular one puts it right yet
                if (what != Joined) {
                    tx.data = true;
                    air.slot();
                    tx.ratio = 7, tx.extra = 1;
                    if (what == MissedRaise) air.lost = [](const Tx& t) { return t.sync(); };
                    while (tx.extra) air.slot();
                    air.lost = [](const Tx&) { return false; };
                }
                uint32_t sticks = air.sticks;
                air.run(5);
                double half = 5e6 / rate->slotUs / 2;
                CHECK(air.wrong == 0 && air.f.state() == State::Following && air.answered > 1000);
                CHECK(abs(air.f.ppm()) <= kPpmSwing * 2000 / rate->slotUs && air.sticks - sticks >= half * 0.98);
                tx.ratio = 1, tx.extra = 1;
                if (what >= MissedBack) air.lost = [](const Tx& t) { return t.sync(); };
                while (tx.extra) air.slot();
                air.lost = [](const Tx&) { return false; };
                sticks = air.sticks;
                air.run(5);
                CHECK(air.sticks - sticks >= half * (what >= MissedBack ? 0.98 : 1.9));
                // The next regular one puts it right at the latest.
                tx.syncs = true;
                air.run(0.7);
                sticks = air.sticks;
                air.run(5);
                CHECK(air.sticks - sticks >= half * 1.9 && air.wrong == 0 && air.f.silentEvery() == 128);
            }
}

// The handset gave no new data for a moment or longer: the hop position stood
// still. For every difference that leaves to our clock's.
static void testStoodStill() {
    int uids = 0;
    for (const Words& w : table("hop.txt")) {
        if (w[0] != "uid") continue;
        ++uids;
        uint8_t uid[6];
        hex(w[1], uid, 6);
        for (const elrs::Rate* rate : {&elrs::kLora500, &elrs::kK1000}) {
            Tx tx(*rate);
            tx.setUid(uid);
            Air air(tx, rnd());
            air.run(2);
            double worstUs = 0;
            for (double seconds : {0.02, 0.6, 1.5})
                for (unsigned hops = 1; hops < elrs::kHops; ++hops) {
                    unsigned ours = tx.hop + (unsigned)(seconds * 1e6 / rate->slotUs / rate->slotsPerHop);
                    tx.stands = (unsigned)(seconds * 1e6 / rate->slotUs);
                    while (tx.stands) air.slot();
                    tx.hop = (ours + elrs::kHops - hops) % elrs::kHops;
                    if (seconds > 1) tx.atUs += rnd() % 5000;
                    double from = tx.atUs, wrongUs = from;
                    while (tx.atUs < from + 2.3e6) {
                        if (air.f.state() != State::Following || air.f.channel() != tx.hops[tx.hop]) wrongUs = tx.atUs;
                        air.slot();
                    }
                    if (wrongUs - from > worstUs) worstUs = wrongUs - from;
                }
            // Its place is given up after 165 hops at LoRa 500 Hz and 620 at
            // K1000 at the latest, and then the next sync packet is waited for.
            CHECK(air.wrong == 0 && worstUs < (rate == &elrs::kLora500 ? 2000000 : 1410000));
        }
    }
    CHECK(uids == 3);

    // Armed, with no sync packets: never followed for long, and given up.
    for (unsigned hops : {1u, 21u, 44u, 80u, 160u, 239u}) {
        Tx tx(elrs::kLora500);
        Air air(tx);
        air.run(5);
        while (tx.hop % 80 != 30) air.slot();
        tx.syncs = false;
        tx.hop = (tx.hop + elrs::kHops - hops) % elrs::kHops;
        double from = tx.atUs;
        while (air.f.state() == State::Following && tx.atUs < from + 3e6) air.slot();
        CHECK(tx.atUs - from < 1.4e6);
        unsigned follows = 0;
        for (int i = 0; i < 20000; ++i) {
            air.slot();
            follows += air.f.state() == State::Following;
        }
        // In another block the kept clock finds it on the sync channel, once:
        // 4 slots, and 3 hops that show that it is wrong.
        CHECK(air.wrong == 0 && follows <= (hops % 80 ? 0 : 20) && air.f.state() != State::Following);
        CHECK(air.f.counts().timesLost == 1);
        tx.syncs = true;
        air.run(0.7);
        CHECK(air.f.state() == State::Following && air.wrong == 0);
    }
}

int main() {
    testHops();
    testSticks();
    testStream("lora500_wide.txt", elrs::kLora500, false);
    testStream("lora500_hybrid.txt", elrs::kLora500, false);
    testStream("k1000_wide.txt", elrs::kK1000, true);
    testStream("k1000_hybrid.txt", elrs::kK1000, true);
    testStream("f1000_wide.txt", elrs::kF1000, false);
    testChange("lora500_rate_change.txt", 36, 0);
    testChange("lora500_switch_change.txt", 29, 1);
    testCoding();
    testSyncRefused();
    testTransmitter();
    testStarts();
    testSilentSlots();
    testLosses();
    testClocks();
    testGoneAndBack();
    testOthers();
    testRateChange();
    testSwitchChange();
    testInStep();
    testAnswers();
    testRaised();
    testStoodStill();
    printf("test_elrs: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
