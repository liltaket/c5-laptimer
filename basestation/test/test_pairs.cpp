// Pairing as a person does it, through /api/pair: the base station's side
// (common/gate_api.cpp, pairs.cpp, base_link.cpp) and the timer's (firmware/
// src/timer_end.cpp, keeper.cpp, gate_link.cpp) whole, with what each stores, over a simulated
// air with channels, losses and other sets. Either end may start again at any
// moment, and they still find each other or can be paired anew.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "course_board.h"
#include "../../firmware/src/mode_record.h"
#include "../../firmware/src/timer_end.h"
#include "../../firmware/test/fake_lap_flash.h"
#include "../../firmware/src/mode_json.h"
#include "gate_api.h"
#include "goggles.h"
#include "laprf_bridge.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;
static const uint32_t kNumbers = 88172645u;   // as it always was: not chosen for what the tests say with it
static uint32_t rndStart = kNumbers, rndNow = kNumbers;
static uint32_t rnd() {
    rndNow ^= rndNow << 13, rndNow ^= rndNow >> 17, rndNow ^= rndNow << 5;
    return rndNow;
}
// For a test whose limits are close to what is usual: it gets the same numbers
// whatever is tested before it. What it says with others: test/over_sets.py.
static void sameNumbers() { rndNow = rndStart; }
static bool overSets = false;
static void figure(const char* what, double value) {
    if (overSets) printf("figure|%s|%.3f\n", what, value);
}
static void random(uint8_t* out, size_t n) {
    while (n--) *out++ = (uint8_t)(rnd() >> 13);
}

struct TimerStore : pairing::Store {
    Bytes record;
    std::string owner;
    bool onlyOwn = false;
    bool full = false;
    bool save(const uint8_t* r, size_t n) override { return full ? false : (record.assign(r, r + n), owner.clear(), onlyOwn = false, true); }
    bool saveOnlyOwn(bool on) override { return full ? false : (onlyOwn = on, true); }
    bool saveName(const char* name) override { return full ? false : (owner = name, true); }
    bool move(const uint8_t* r, size_t n) override { return full ? false : (record.assign(r, r + n), true); }
    bool erase() override { return full ? false : (record.clear(), owner.clear(), onlyOwn = false, true); }
};
struct BaseStore : base::Pairs::Keep {
    using Pairs = base::Pairs;
    Bytes places[Pairs::kPlaces];
    Bytes &pair = places[0], &pending = places[Pairs::kPending];
    std::string owner;
    uint8_t use = 0xFF;
    bool full = false, noUse = false, onlyOwn = false;
    bool loadOnlyOwn() override { return onlyOwn; }
    bool saveOnlyOwn(bool on) override { return full ? false : (onlyOwn = on, true); }
    size_t load(unsigned at, uint8_t (&out)[Pairs::kStored]) override {
        const size_t n = places[at].size();
        if (n) memcpy(out, places[at].data(), n < sizeof out ? n : sizeof out);
        return n;
    }
    bool save(unsigned at, const uint8_t* r, size_t n) override { return full ? false : (places[at].assign(r, r + n), true); }
    uint8_t loadUse() override { return use; }
    bool saveUse(uint8_t at) override { return full || noUse ? false : (use = at, true); }
    void loadOwner(char (&name)[pairing::kOwnerBytes + 1]) override { snprintf(name, sizeof name, "%s", owner.c_str()); }
    bool saveOwner(const char* name) override { return full ? false : (owner = name, true); }
};
// The same pair at both ends.
static bool same(const Bytes& base, const Bytes& timer) {
    return base.size() == base::Pairs::kStored && !timer.empty() && !memcmp(base.data(), timer.data(), timer.size());
}

static uint8_t key[ota::kPublicKeyBytes], manifest[ota::kManifestBytes];   // firmware/test/fixtures/ota
struct Slots : ota::Platform {   // never written: only update mode as such is needed here
    bool trial = false;
    void running(uint8_t (&id)[ota::kIdBytes], char (&version)[ota::kInfoVersion + 1], bool* onTrial) override {
        memset(id, 1, sizeof id), version[0] = 0, *onTrial = trial;
    }
    bool readRunning(uint32_t, uint8_t*, size_t) override { return false; }
    uint32_t slotSize() override { return 0x1E0000; }
    bool slotBegin(uint32_t) override { return false; }
    bool slotWrite(const uint8_t*, size_t) override { return false; }
    bool slotFinish() override { return false; }
    void slotAbort() override {}
    bool slotActivate() override { return false; }
    bool keepManifest(const uint8_t*) override { return false; }
    void restart(bool) override {}
    void confirm() override {}
    ota::Error mayUpdate() override { return ota::Error::None; }
};

static_assert(air::kNear.bwHz == air::kModulation.bwHz, "a speed here is a spreading factor");
// A radio's speed. What was on its way when it changed is not heard.
struct Speed {
    uint8_t sf = air::kModulation.sf;
    uint32_t sinceMs = 0;
    bool is(const air::Modulation& m, uint32_t at) {
        if (sf == m.sf) return false;
        sf = m.sf, sinceMs = at;
        return true;
    }
    bool hears(uint8_t other, uint32_t fromMs) const { return sf == other && sinceMs <= fromMs; }
};

struct Timer : TimerEnd::Rest {   // as lora.cpp has it
    uint32_t id;
    uint16_t boot;
    TimerStore store;
    Slots slots;
    std::unique_ptr<gate::Station> station;
    std::unique_ptr<pairing::Keeper> keeper;
    std::unique_ptr<ota::Device> device;
    std::unique_ptr<TimerEnd> end;
    std::map<uint8_t, int> done;
    uint8_t number = 0;   // the last command's
    bool inRound = false, noLights = false;
    std::vector<racelogic::Round> rounds;
    uint8_t changes = 0;   // of the rounds
    bool older = false;   // firmware from before pairing
    bool goesNear = true;
    uint32_t khz = 0, deafUntil = 0, now = 0;
    Speed speed;
    float snr = 9;   // both ways
    int rssi = -60;  // at a search
    laps::Store* laps = nullptr;   // on its flash
    gate::Slot seats[gate::kSeats], owners[gate::kSeats];   // now, and what they are without a guest
    laps::Store* modes = nullptr;  // there too
    int modesAsked = 0;
    bool resting = false;
    uint32_t behindMs = 0;         // its clock
    int batPct = 0;                // 0: not known
    uint8_t polls = 0;             // heard
    int notNow = 0;                // so many times it is busy there
    uint64_t utcMs = 0;            // of its GPS
    int told = 0;                  // the time, as in date
    laps::Record date;
    explicit Timer(uint32_t i) : id(i), boot((uint16_t)(i * 100)) { start(0); }
    void start(uint32_t at, bool updating = false) {
        station.reset(new gate::Station(gate::kDefaultNet, ++boot));
        keeper.reset(new pairing::Keeper(id, gate::kDefaultNet, random, store));
        // nowMs goes on over a start here: no exchange waits for it.
        keeper->begin({store.record.data(), store.record.size(), store.owner.c_str(), store.onlyOwn});
        update(updating, at);
        deafUntil = at + 300;
        khz = pairing::khz(end->channel(at));
        speed = Speed();
    }
    void update(bool on, uint32_t at) {   // into update mode, or out of it
        device.reset(new ota::Device(slots, key));
        CHECK(!on || device->startUpdate(manifest, at));
        end.reset(new TimerEnd(*station, *keeper, *device, *this));
    }
    // What it says at once; tick() has the rest.
    Bytes hears(const Bytes& air, uint32_t at) {
        uint8_t out[sx::kMaxPayload];
        now = at;
        if (loan) return lent(air, at);
        lorapkt::Packet p;
        if (older && lorapkt::decode(air.data(), air.size(), p)) {
            if (p.type >= lorapkt::kTypePairFind && p.type <= lorapkt::kTypePairCancel) return Bytes();
            gate::Poll q;
            if (gate::decodePoll(p, q) && gate::asksOlder(q)) {   // to it a poll like any other
                station->accept(q);
                const size_t n = station->reply(q, state(), 0, out, sizeof out);
                return Bytes(out, out + n);
            }
        }
        const size_t n = end->hears(air.data(), air.size(), out, at).n;
        return Bytes(out, out + n);
    }
    Bytes tick(uint32_t at, bool sending) {
        if (sending) return Bytes();
        uint8_t out[sx::kMaxPayload];
        const size_t n = keeper->send(at, out, sizeof out);
        if (!n && !keeper->waits()) khz = pairing::khz(end->channel(at));
        if (at % 100 == id % 100 || now + 20 > at) speed.is(end->near(at) ? air::kNear : air::kModulation, at);   // as its task looks: after a packet, or ten times a second
        return Bytes(out, out + n);
    }
    // The rest of the timer.
    bool execute(const gate::Poll& q, gate::Refusal&) override {
        number = q.cmdSeq;
        gate::SetSlot set;
        if (q.cmd == gate::kCmdSetSlot && q.argLen == 7) ++done[q.args[3]];
        if (gate::setSlotArgs(q, set) && set.seat < gate::kSeats) seats[set.seat] = {set.on, set.mhz, set.threshold};
        if (q.cmd == gate::kCmdTime) {
            ++told;
            CHECK(gate::timeArgs(q, &date) && date.start == boot);
        }
        return true;
    }
    gate::State state() override {
        gate::State s;
        s.goesNear = goesNear;
        s.nowMs = now - behindMs;
        s.pollSnrQ = (int8_t)(snr * 4);
        s.utcMs = utcMs;
        s.resting = resting;
        s.power.source = hw::Source::Battery;
        if (batPct) s.power.batMv.set(3800), s.power.batPct.set(batPct), s.power.battery.set(true);
        s.pollsHeard = ++polls;
        s.slotsCurrent = true;
        std::copy(seats, seats + gate::kSeats, s.slots);
        s.race = round();
        s.ota = device->info();
        s.session.rounds = rounds.data();
        s.session.count = (uint8_t)rounds.size();
        s.session.changes = changes;
        return s;
    }
    // Flown: a round, and so many passes in it.
    void fly(unsigned passes, uint32_t at) {
        racelogic::Round r;
        r.n = (uint16_t)(rounds.size() + 1);
        r.startMs = at;
        for (unsigned i = 0; i < passes; ++i) station->addPass(0, at + i, 2000);
        r.endMs = at + passes;
        rounds.push_back(r);
        ++changes;
    }
    bool savesLaps() override { return laps; }
    laps::Place newestSaved() override { return laps->newest(); }
    bool savedPage(laps::Place before, gate::SavedPage* p) override {
        if (notNow) return --notNow, false;
        *p = gate::SavedPage();
        p->before = before, p->area = laps->area(), p->clearing = laps->clearing();
        const int n = laps->run(before, p->records, gate::kSavedPerReply, &p->first);
        p->count = (uint8_t)n;
        return n >= 0;
    }
    bool savesModes() override { return modes; }
    bool modesPage(laps::Place before, gate::SavedPage* p) override {
        ++modesAsked;
        CHECK(!inRound);
        *p = gate::SavedPage();
        p->before = before, p->area = modes->area();
        const int n = modes->run(before, p->records, gate::kSavedPerReply, &p->first);
        p->count = (uint8_t)n;
        return n >= 0;
    }
    bool loseClear = false;   // its power goes before the clear is on flash
    void clearSaved(laps::Place to) override { CHECK(loseClear || laps->clear(to, boot) == laps::Store::Wrote::Yes); }
    bool racing() override { return inRound; }
    void stopRound() override {
        if (!stuck) inRound = false;
    }
    bool guest(bool on) override {
        if (notReady && notReady--) return false;
        CHECK(on != visited);
        visited = on;
        if (on) std::copy(seats, seats + gate::kSeats, owners);
        else std::copy(owners, owners + gate::kSeats, seats);
        return true;
    }
    int notReady = 0;     // its scan is busy, for so many questions
    bool visited = false;
    bool stuck = false;   // its round does not stop
    bool loan = false;    // as firmware from before guests, which does not say what of its owner's is off
    // It answers its owner, and hears nobody else.
    Bytes lent(const Bytes& air, uint32_t at) {
        uint8_t out[sx::kMaxPayload], plain[sx::kMaxPayload];
        size_t m;
        lorapkt::Packet p;
        gate::Poll q;
        const pairing::Keeper::Got got = keeper->open(air.data(), air.size(), plain, &m, {}, at);
        if (got == pairing::Keeper::Got::Send) return Bytes(plain, plain + m);
        if (got != pairing::Keeper::Got::Call || !lorapkt::decode(plain, m, p) || !gate::decodePoll(p, q)) return Bytes();
        if (q.cmd == gate::kCmdTake) stopRound(), keeper->endGuest(at), loan = false;
        uint8_t body[8] = {(uint8_t)q.net, (uint8_t)(q.net >> 8), (uint8_t)boot, (uint8_t)(boot >> 8), 0, round(), 'B', 'o'};
        m = lorapkt::encode(lorapkt::kTypeGateLent, 0, body, sizeof body, plain, sizeof plain);
        const size_t n = keeper->close(plain, m, out, sizeof out);
        return Bytes(out, out + n);
    }
    uint8_t round() override { return inRound ? gate::kRaceRunning : gate::kRaceStopped; }
    bool raceFrom(uint32_t*) override { return false; }
    bool dark() override { return noLights; }
};

// The base station's free memory: heap less the links made for its other timers.
static size_t heap = SIZE_MAX;
static const base::Crew* heapOf = nullptr;
static size_t freeBytes() {
    size_t n = heap;
    for (unsigned i = 0; heapOf && i < base::Crew::kOthers; ++i) n -= heapOf->link(i) ? sizeof(base::Link) : 0;
    return n;
}

struct Set {   // a base station, as its main.cpp has it
    std::unique_ptr<base::Link> link;
    std::unique_ptr<base::Updater> updater;
    std::unique_ptr<base::Pairs> pairs;
    std::unique_ptr<base::Crew> crew;   // before the link and the pairs: it uses both
    BaseStore store;
    uint32_t khz = pairing::khz(0);
    Speed speed;
    // The modem is asked over a serial line for a channel and a speed, is on
    // them somewhat later and says so then.
    struct Modem {
        bool asked = false, there = false, unsaid = false;   // unsaid: that word is lost
        uint32_t khz = pairing::khz(0), sinceMs = 0, askedMs = 0, dueMs = 0;
        air::Modulation mod = air::kModulation, was = air::kModulation;
        uint32_t confirmed = pairing::khz(0);
    } modem;
    bool trial = false;   // its own new firmware not kept yet
    bool sim = false;   // the simulator has its receiver board: nothing here is run
    bool fast = false, sending = false;   // fast: an update has the radio
    bool away = false;                    // an update has the timer on everybody's channel
    int answers = 0;   // of timers, to the link
    FakeFlash flash{8};
    base::LapCopy copy;   // of the timer's laps
    FakeFlash modesFlash{4};
    base::LapCopy modes;   // and of its power modes
    explicit Set(uint32_t now) { start(now); }
    void start(uint32_t now) {
        crew.reset();
        link.reset(new base::Link);
        link->setRun(rnd() | 1);
        pairs.reset(new base::Pairs(*link, random, store));
        CHECK(copy.begin(flash, rnd(), pairs.get()));
        link->keepLaps(copy);
        CHECK(modes.begin(modesFlash, rnd(), pairs.get()));
        link->keepModes(modes);
        updater.reset(new base::Updater(*link, key));
        pairs->begin(now);
        crew.reset(new base::Crew(*link, *pairs, random, freeBytes));
        sending = false;
    }
    base::Gate gate() { return {*link, *updater, *pairs, *crew}; }
};

struct World {
    struct Packet {
        Bytes data;
        uint32_t from, to, khz;
        uint8_t sf;
        int sender;   // set index, 100 + timer index, or -1
        enum class Of : uint8_t { Link, Pairs } of = Of::Link;
        bool spoiled = false;
    };
    std::vector<std::unique_ptr<Set>> sets;
    std::vector<Timer*> timers;
    std::vector<Packet> air;
    uint32_t now = 20000;   // a timer's own start counts as an exchange
    unsigned lossPct = 0;
    uint32_t modemMs = 10, modemMoreMs = 0;   // the base station's radio takes so long to change, and up to so much more
    unsigned unsaidPct = 0;                   // its word that it has is lost
    std::map<uint32_t, uint32_t> busy;   // somebody else's packets: a channel, every so many ms
    Set& add() { return sets.emplace_back(new Set(now)), *sets.back(); }
    void send(const Bytes& d, int sender, uint32_t khz, uint32_t after, Packet::Of of = Packet::Of::Link, uint8_t sf = air::kModulation.sf) {
        if (d.empty()) return;
        Packet p{d, now + after, now + after + air::airtimeUs({sf, air::kModulation.bwHz}, d.size()) / 1000 + 1, khz, sf, sender, of};
        for (Packet& o : air)
            if (o.khz == khz && o.to > p.from && o.from < p.to) o.spoiled = p.spoiled = true;
        air.push_back(p);
    }
    std::function<bool(const Packet&)> drops;   // that one reaches nobody
    bool lost() { return lossPct && rnd() % 100 < lossPct; }
    // That signal is too weak for the speed: 2.7 dB more or less from packet to packet.
    bool weak(float snr, uint8_t sf) {
        if (snr >= 5) return false;
        float noise = 0;
        for (int i = 0; i < 12; ++i) noise += (float)(rnd() % 1000) / 1000 - .5f;
        return snr + 2.7f * noise < air::snrLimitDb(sf);
    }
    bool onAir(int sender) const {
        for (const Packet& p : air)
            if (p.sender == sender) return true;
        return false;
    }
    // As configureModem() in main.cpp. True when it is on what is wanted.
    bool configured(Set& s, uint32_t khz) {
        Set::Modem& m = s.modem;
        if (m.asked && !m.there && now >= m.dueMs) {
            m.there = true;
            if (s.khz != m.khz) s.khz = m.khz, m.sinceMs = now;
            s.speed.is(m.mod, now);
            if (!m.unsaid) m.asked = false, m.confirmed = m.khz, m.was = m.mod;
        }
        const air::Modulation& mod = s.crew->modulation();
        if (!modemMs && !modemMoreMs) {
            if (s.khz != khz) s.khz = khz, m.sinceMs = now;
            s.speed.is(mod, now);
            return true;
        }
        if (!m.asked && m.confirmed == khz && m.was == mod) return true;
        if (!m.asked || now - m.askedMs >= 1000) {
            m.asked = true, m.there = false, m.unsaid = unsaidPct && rnd() % 100 < unsaidPct;
            m.khz = khz, m.mod = mod, m.askedMs = now;
            m.dueMs = now + modemMs + (modemMoreMs ? rnd() % (modemMoreMs + 1) : 0);
        }
        return false;
    }
    void step() {
        ++now;
        for (auto& b : busy)
            if (now % b.second == 0) send(Bytes{lorapkt::kMagic, 2, lorapkt::kTypeGatePoll, 0, 0, 4, 1, 2, 3, 4}, -1, b.first, 0);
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
                if (p.of == Packet::Of::Pairs) s.pairs->sendDone(now);
                else s.crew->sendDone(true, now);
            }
            if (p.spoiled || (drops && drops(p))) continue;
            for (size_t k = 0; k < sets.size(); ++k) {
                Set& s = *sets[k];
                if (p.sender == (int)k || s.sim || s.khz != p.khz || s.modem.sinceMs > p.from || !s.speed.hears(p.sf, p.from) || s.sending || lost()) continue;
                const float snr = p.sender >= 100 ? timers[p.sender - 100]->snr : 9;
                if (weak(snr, p.sf)) continue;
                if (s.pairs->received(p.data.data(), p.data.size(), p.sender >= 100 ? timers[p.sender - 100]->rssi : -60, now)) continue;
                s.answers += p.sender >= 100;
                if (s.crew->received(p.data.data(), p.data.size(), -60, snr, now)) continue;
                s.link->received(p.data.data(), p.data.size(), -60, snr, now);
            }
            for (size_t k = 0; k < timers.size(); ++k) {
                Timer& t = *timers[k];
                if (p.sender == 100 + (int)k || t.khz != p.khz || !t.speed.hears(p.sf, p.from) || now < t.deafUntil || onAir(100 + (int)k) || lost() || weak(t.snr, p.sf)) continue;
                send(t.hears(p.data, now), 100 + (int)k, t.khz, 8, Packet::Of::Link, t.speed.sf);
            }
        }
        for (size_t k = 0; k < sets.size(); ++k) {
            Set& s = *sets[k];
            if (s.sending || s.sim) continue;
            s.updater->tick(now);
            s.gate().follow(s.trial, now);
            if (s.fast || s.away) s.crew->follow(false, now);   // as Gate::follow() during an update
            if (now % 100 == 0) s.copy.tick(now, !s.link->busy(now)), s.modes.tick(now, !s.link->busy(now));
            const uint32_t khz = s.pairs->khz(s.fast, s.fast || s.away, s.fast || s.away, now);
            if (!configured(s, khz) || s.fast || s.pairs->closed()) continue;
            s.crew->tuned(now);
            uint8_t out[sx::kMaxPayload];
            size_t n = s.pairs->poll(now, out, sizeof out);
            Packet::Of of = Packet::Of::Pairs;
            if (!n && !s.pairs->active()) n = s.link->poll(now, out, sizeof out), of = Packet::Of::Link;
            if (!n) n = s.crew->poll(now, out, sizeof out), of = Packet::Of::Link;
            if (n) s.sending = true, send(Bytes(out, out + n), (int)k, s.khz, 0, of, s.speed.sf);
        }
        for (size_t k = 0; k < timers.size(); ++k)
            if (now >= timers[k]->deafUntil) send(timers[k]->tick(now, onAir(100 + (int)k)), 100 + (int)k, timers[k]->khz, 0, Packet::Of::Link, timers[k]->speed.sf);
    }
    void run(uint32_t ms) {
        for (uint32_t end = now + ms; now < end;) step();
    }
    std::string get(Set& s) { return api(s, "GET", "", 200); }
    std::string api(Set& s, const char* method, const std::string& form, int want, const char* path = "/api/pair") {
        static char out[16384];
        size_t len = 0;
        const int status = s.gate().api(method, path, form.c_str(), s.trial, s.sim, now, out, sizeof out, &len);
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
    // Why the simulator may not start, or "".
    std::string against(Set& s, bool ownUpdate = false) {
        const char* why = s.gate().simAgainst(ownUpdate, now);
        return why ? why : "";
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
        // A search beside a link in use may miss the timer: look again.
        for (int i = 0; post(s, "do=find"), !until(s, id, pairing::kFindMs); ++i) {
            printf("  not found: %s\n", get(s).c_str());
            if (i == 2) return false;
        }
        snprintf(id, sizeof id, "do=blink&id=%08lX", (unsigned long)t.id);
        post(s, id);
        if (!until(s, "\"step\":\"row\"", 16000)) return printf("no row: %s\n", get(s).c_str()), false;
        char row[pairing::kRowText];
        pairing::text(t.keeper->row(), row);
        CHECK(get(s).find(std::string("\"row\":") + row) != std::string::npos && t.keeper->look(now) == pairing::Keeper::Look::Row);
        post(s, "do=add");
        return until(s, "\"step\":\"added\"", 40000);
    }
    // And in use, whatever was before.
    bool pairUse(Set& s, Timer& t) {
        char form[40];
        snprintf(form, sizeof form, "do=use&id=%08lX", (unsigned long)t.id);
        return pair(s, t) && (post(s, form), true);
    }
    // Used by that one: looked for, and one press.
    bool visit(Set& s, Timer& t) {
        const std::string id = text(t.id);
        for (int i = 0; i < 20; ++i) {
            post(s, "do=find");
            if (!until(s, ("{\"id\":\"" + id + "\",\"rssi\":-60,\"state\":\"alone\",\"no\":null").c_str(), pairing::kFindMs)) {
                post(s, "do=cancel");
                run(30000);
                continue;
            }
            post(s, "do=guest&id=" + id);
            CHECK(get(s).find("\"step_id\":\"" + id + "\",\"step\":\"joining\"") != std::string::npos && get(s).find("\"pending\":null") != std::string::npos);
            for (const uint32_t end = now + 60000; now < end && get(s).find("\"step\":\"joining\"") != std::string::npos;) run(100);
            if (s.pairs->inUse() == t.id && t.keeper->guest()) return linked(s, t, 20000);
        }
        return false;
    }
    void leaves(Set& s) {   // as one whose computer is off, but for what it holds
        while (s.sending) step();
        s.sim = true;
        s.link->radioLeaves();
    }
    bool lend(Timer& t, Set& to, Set& owner) {
        leaves(owner);
        run(2000);
        return visit(to, t);
    }
    // It is on again, and one press.
    void takes(Set& owner) {
        owner.sim = false;
        post(owner, "do=take");
    }
    static std::string text(uint32_t id) {
        char s[9];
        snprintf(s, sizeof s, "%08lX", (unsigned long)id);
        return s;
    }
    std::string near(Set& s) { return api(s, "GET", "", 200, "/api/timers"); }
    // The page is open, and asks for the timers each second.
    bool shows(Set& s, const std::string& what, uint32_t ms) {
        for (const uint32_t end = now + ms; now < end; run(1000))
            if (near(s).find(what) != std::string::npos) return true;
        return false;
    }
};
static bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

// What a base station stores of a timer that is not there.
static Bytes stored(uint32_t id, uint8_t channel = 1) {
    pairing::Record gone;
    gone.id = id, gone.channel = channel;
    uint8_t net[2];
    random(net, sizeof net);
    gone.pair.net = (uint16_t)(net[0] | net[1] << 8);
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
    CHECK(has(w.get(s), "\"state\":\"unpaired\",\"id\":null,\"khz\":2482000,\"owner\":\"\",\"pending\":null,\"damaged\":0,\"step_id\":null,\"step\":\"idle\",\"why\":null,\"timers\":[],\"found\":[],\"older\":false,\"row\":null,\"row_ms\":0,\"left_s\":0,\"aside\":null,\"only_own\":false}"));
    w.timers = {&t};
    CHECK(w.linked(s, t, 20000));   // unpaired, as before
    w.timers = {&t, &other};
    CHECK(w.pair(s, t));
    CHECK(has(w.get(s), "\"state\":\"paired\",\"id\":\"00000007\"") && t.keeper->is() == pairing::Keeper::Is::Owned);
    CHECK(has(w.get(s), "\"timers\":[{\"id\":\"00000007\",\"name\":\"\",\"use\":true,\"mine\":true,\"owner\":\"\",\"only_own\":null,\"guest\":null,\"owner_seats\":null}]"));
    CHECK(s.store.pending.empty() && same(s.store.pair, t.store.record) && s.store.use == 0);
    CHECK(w.linked(s, t, 20000) && s.khz != 2482000 && t.khz == s.khz);
    int carried = 0;
    for (uint8_t i = 0; i < 10; ++i) carried += w.carries(s, t, (uint8_t)(10 + i));
    CHECK(carried >= (loss ? 9 : 10) && other.done.empty() && other.keeper->is() == pairing::Keeper::Is::Unowned);
    // Not while something speaks against it.
    s.trial = true;
    for (const char* f : {"do=find", "do=blink&id=00000008", "do=forget", "do=stop", "do=guest&id=00000008", "do=use&id=00000007"}) w.post(s, f, 400);
    s.trial = false;
    for (const char* f : {"do=add", "do=blink", "do=blink&id=8", "do=blink&id=0000000G", "", "do=x", "do=owner", "do=owner&name=a\"b", "do=unlock", "do=guest", "do=guest&id=00000008", "do=guest&id=00000007", "do=stop&id=00000008", "do=use", "do=use&id=00000008",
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
    t.inRound = true;
    w.post(s, "do=forget");
    CHECK(has(w.get(s), "\"step\":\"forgetting\""));
    CHECK(w.until(s, "it may still hold the pair", 10000) && has(w.get(s), "\"state\":\"paired\""));
    t.inRound = false;
    w.run(3000);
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
    t.update(true, w.now);
    CHECK(w.linked(s, t, 20000));
    w.run(5000);
    w.post(s, "do=forget");
    CHECK(w.until(s, "\"step\":\"failed\"", 12000));
    CHECK(has(w.get(s), "\"state\":\"paired\"") && !s.store.pair.empty());
    CHECK(t.keeper->is() == pairing::Keeper::Is::Owned && !t.store.record.empty());
    // Its storage refuses: the same.
    t.update(false, w.now);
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
        if (t.keeper->open(d.data(), d.size(), out, &n, pairing::Keeper::Now(), at) != pairing::Keeper::Got::Packet) break;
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

// The next timer gets the channel of the others, however busy it is.
static void sameChannel() {
    std::map<uint32_t, int> chosen;
    for (int i = 0; i < 6; ++i) {
        Timer t(7), u(8);
        World w;
        w.timers = {&t, &u};
        Set& s = w.add();
        CHECK(w.pair(s, t) && w.linked(s, t, 20000));
        const uint32_t khz = s.khz;
        ++chosen[khz];
        w.busy = {{khz, 1900}};
        u.start(w.now);
        CHECK(w.pair(s, u) && w.linked(s, t, 20000) && s.khz == khz);
        // Both at once: on a channel that busy one of them can be without an answer for some seconds.
        const auto both = [&] { return s.crew->of(8) && s.crew->of(8)->linkUp(w.now) && s.link->linkUp(w.now); };
        for (const uint32_t end = w.now + 20000; w.now < end && !both();) w.step();
        CHECK(both() && u.khz == khz);
    }
    CHECK(chosen.size() > 1);
    // From before, on two channels: where most are, else where the one in use is.
    // One lent to it, as older firmware stored it, is let go of.
    struct { std::vector<uint8_t> on; unsigned use; bool lent; uint8_t want; } const from[] = {
        {{1, 3, 3}, 0, false, 3}, {{1, 3}, 1, false, 3}, {{1, 3}, 0, false, 1}, {{2, 3}, 0, true, 3}};
    for (const auto& f : from) {
        Timer u(8);
        World w;
        w.timers = {&u};
        Set& s = w.add();
        for (unsigned k = 0; k < f.on.size(); ++k) s.store.places[k] = stored(0x100 + k, f.on[k]);
        if (f.lent) s.store.places[0][pairing::kRecordBytes] = 1;
        s.store.use = (uint8_t)f.use;
        s.start(w.now);
        CHECK(s.store.places[0].empty() == f.lent && has(w.get(s), "00000100") != f.lent);
        CHECK(w.pair(s, u) && w.linked(s, u, 20000) && s.khz == pairing::khz(f.want));
    }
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
            if (!s.store.pending.empty()) w.post(s, "do=cancel&alone=1");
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
        t.start(w.now, i % 2);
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
    w.run(20);
    CHECK(s.khz == 2482000);
    s.fast = false;
    t.update(false, w.now);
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
    const std::string kims = "{\"id\":\"00000007\",\"rssi\":-60,\"state\":\"alone\",\"no\":null,\"owner\":\"Kim\"}";
    w.run(62000);   // a link in use leaves no room for a search
    w.post(b, "do=find");
    CHECK(w.until(b, "\"step\":\"idle\"", pairing::kFindMs + pairing::kFindOlderMs));   // the search ends by itself
    CHECK(has(w.get(b), kims.c_str()));
    CHECK(w.linked(b, u, 20000) && w.linked(a, t, 5000));
    w.post(b, "do=forget");
    CHECK(w.until(b, "\"state\":\"unpaired\"", 10000));
    CHECK(has(w.api(b, "POST", "do=blink&id=00000007", 400), "it has an owner"));
    w.post(a, "do=forget");
    CHECK(w.until(a, "\"state\":\"unpaired\"", 10000));
    w.run(62000);   // it uses the timer without a pair now
    CHECK(w.pair(b, t) && w.linked(b, t, 20000));
}

// Two friends' timers near: either can be used, whichever answers first and
// whichever is heard best.
static void twoFriends() {
    for (int i = 0; i < 4; ++i) {
        Timer t(7), u(8);
        World w;
        w.timers = {&t, &u};
        Set &a = w.add(), &c = w.add(), &b = w.add();
        w.post(a, "do=owner&name=Kim"), w.post(c, "do=owner&name=Robin");
        CHECK(w.pair(a, t) && w.pair(c, u) && w.linked(a, t, 20000) && w.linked(c, u, 20000));
        for (const uint32_t end = w.now + 60000; w.now < end && (t.store.owner != "Kim" || u.store.owner != "Robin");) w.step();
        w.post(a, "do=cancel"), w.post(c, "do=cancel");   // "added" has been seen
        (i % 2 ? t : u).rssi = -50;
        w.run(62000);   // a link in use leaves no room for a search
        w.post(b, "do=find");
        CHECK(w.until(b, "{\"id\":\"00000007\",\"rssi\"", pairing::kFindMs) && w.until(b, "{\"id\":\"00000008\",\"rssi\"", pairing::kFindMs));
        w.step();
        const std::string page = w.near(b);
        CHECK(has(page, "{\"id\":\"00000007\",\"owner\":\"Kim\"") && has(page, "{\"id\":\"00000008\",\"owner\":\"Robin\""));
        w.post(b, i < 2 ? "do=guest&id=00000007" : "do=guest&id=00000008");
        CHECK(w.linked(b, i < 2 ? t : u, 60000));
    }
}

// How many answers a race's link gets in each 5 s, from now on.
static std::vector<int> pace(World& w, Set& s, int times) {
    std::vector<int> v;
    for (int i = 0; i < times; ++i) {
        const int before = s.answers;
        w.run(5000);
        v.push_back(s.answers - before);
        printf(" %d", v.back());
    }
    return v;
}

// The packets of a pairing are no other set's: the link has its full pace
// right after its own, and beside somebody's search it only loses to
// collisions.
static void paceBesidePairing() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& a = w.add();
    CHECK(w.pair(a, t) && w.linked(a, t, 20000));
    t.inRound = true;
    w.run(1000);
    printf("  answers in 5 s of a race, after its pairing:");
    const std::vector<int> after = pace(w, a, 8);
    Set& b = w.add();
    w.post(b, "do=find");
    printf("; beside a search:");
    const std::vector<int> beside = pace(w, a, 6);
    printf("\n");
    int first = 0, last = 0, searched = 0;
    for (int i = 0; i < 4; ++i) first += after[i], last += after[4 + i];
    for (int i = 0; i < 6; ++i) searched += beside[i];
    CHECK(last >= 4 * 15 && first * 10 >= last * 9);
    CHECK(searched * 4 * 10 >= last * 6 * 7);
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
    for (const char* f : {"do=blink&id=00000008", "do=blink&id=00000007"}) CHECK(has(w.api(s, "POST", f, 400), "add it again or give it up first"));
    t.deafUntil = 0;
    w.post(s, "do=find");
    CHECK(w.until(s, "\"state\":\"alone\"", pairing::kFindMs));   // its own, though it does not know
    w.post(s, "do=cancel");
    for (const char* f : {"do=blink&id=00000007", "do=guest&id=00000007"}) CHECK(has(w.api(s, "POST", f, 400), "add it again or give it up first"));
    CHECK(same(s.store.pending, t.store.record));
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

// Added at the timer, which then has a guest before its owner knows: it is
// theirs all the same.
static void addedWithAGuest() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& a = w.add();
    w.post(a, "do=blink&id=00000007");
    CHECK(w.until(a, "\"step\":\"row\"", 16000));
    w.post(a, "do=add");
    for (uint32_t end = w.now + 15000; w.now < end && t.store.record.empty();) w.step();
    for (World::Packet& p : w.air) p.spoiled = true;
    t.deafUntil = w.now + 2000;
    w.post(a, "do=cancel");
    w.run(2000);
    Set& b = w.add();
    w.run(62000);
    CHECK(w.visit(b, t) && has(w.get(a), "\"pending\":\"00000007\""));
    t.inRound = true;
    w.post(a, "do=add");
    CHECK(w.until(a, "\"step\":\"added\"", 40000) && same(a.store.pair, t.store.record) && t.keeper->guest());
    CHECK(w.until(a, "\"guest\":{\"by\":", 150000));
    w.post(a, "do=take");
    w.run(30000);
    CHECK(t.keeper->guest() && has(w.get(a), "\"back\":true"));
    t.inRound = false;
    CHECK(w.linked(a, t, 60000) && !t.keeper->guest());
}

// The base station's storage fails when the timer has the pair: the only key
// stays pending, whatever is tried, until it is stored in its place.
static void storedLate() {
    for (int how = 0; how < 3; ++how) {
        Timer t(7);
        World w;
        w.timers = {&t};
        Set& s = w.add();
        w.post(s, "do=blink&id=00000007");
        CHECK(w.until(s, "\"step\":\"row\"", 16000));
        w.post(s, "do=add");
        for (uint32_t end = w.now + 15000; w.now < end && s.store.pending.empty();) w.step();
        s.store.full = true;
        CHECK(w.until(s, "\"step\":\"failed\",\"why\":\"the base station could not store the pair: add it again\"", 20000));
        CHECK(has(w.get(s), "\"state\":\"unpaired\"") && has(w.get(s), "\"pending\":\"00000007\"") && same(s.store.pending, t.store.record));
        s.store.full = false;
        for (const char* f : {"do=blink&id=00000007", "do=blink&id=00000008"}) CHECK(has(w.api(s, "POST", f, 400), "add it again or give it up first"));
        if (how == 0) w.post(s, "do=add");
        if (how == 1) s.start(w.now);   // goes on by itself
        if (how == 2) {                 // no place for it, and others in use
            for (unsigned k = 0; k < base::Pairs::kTimers; ++k) s.store.places[k] = stored(0x100 + k);
            s.start(w.now);
            CHECK(has(w.get(s), "\"step\":\"idle\"") && !s.pairs->active() && has(w.get(s), "\"pending\":\"00000007\""));   // no wait for the ones in use
            w.post(s, "do=add");
            CHECK(w.until(s, "\"step\":\"failed\",\"why\":\"it holds eight timers, the most it can: forget one, then add it again\"", 20000));
            CHECK(same(s.store.pending, t.store.record));
            w.post(s, "do=forget&alone=1&id=00000102");
            w.post(s, "do=add");
        }
        CHECK(w.until(s, "\"step\":\"added\"", 20000) && w.linked(s, t, 20000) && s.store.pending.empty() && same(s.store.places[how == 2 ? 2 : 0], t.store.record));
    }
}

// What a search hears is anybody's word. That a timer is free, also when it
// is true, never decides over the key held here.
static void keyKept() {
    // The timer stored the pair and nobody heard it say so, after a search that
    // still lists it as free.
    for (bool added : {false, true}) {
        Timer t(7);
        World w;
        w.timers = {&t};
        Set& s = w.add();
        w.post(s, "do=blink&id=00000007");
        CHECK(w.until(s, "\"step\":\"row\"", 16000));
        t.deafUntil = ~0u;
        w.post(s, "do=add");
        w.run(pairing::kRowMs / 2);
        w.post(s, "do=cancel");
        CHECK(t.store.record.empty() && has(w.get(s), "\"pending\":\"00000007\""));
        t.deafUntil = 0;
        w.post(s, "do=find");
        CHECK(w.until(s, "\"state\":\"free\"", pairing::kFindMs));   // its row is up
        w.post(s, "do=add");
        for (uint32_t end = w.now + 15000; w.now < end && t.store.record.empty();) w.step();
        if (added) {
            CHECK(w.until(s, "\"step\":\"added\"", 20000));
        } else {
            for (World::Packet& p : w.air) p.spoiled = true;
            t.deafUntil = w.now + 2000;
            w.post(s, "do=cancel");
            w.run(2000);
        }
        CHECK(!has(w.get(s), "\"state\":\"free\""));
        CHECK(has(w.api(s, "POST", "do=blink&id=00000007", 400), added ? "forget it here first" : "give it up first"));
        CHECK(same(added ? s.store.pair : s.store.pending, t.store.record));
        if (!added) w.post(s, "do=add");
        CHECK(w.linked(s, t, 20000) && same(s.store.pair, t.store.record));
    }
    // Somebody near says that a timer in use here, or being added, is free.
    for (bool pending : {false, true}) {
        Timer t(7);
        World w;
        w.timers = {&t};
        Set& s = w.add();
        CHECK(w.pair(s, t) && w.linked(s, t, 20000));
        if (pending) s.store.pending = s.store.pair, s.store.pair.clear(), w.timers.clear(), s.start(w.now), w.post(s, "do=cancel"), w.timers = {&t};
        const Bytes key = t.store.record;
        w.post(s, "do=find");
        const uint8_t body[] = {7, 0, 0, 0, 0};
        lorapkt::Packet lie;
        uint8_t raw[sx::kMaxPayload];
        const size_t n = lorapkt::encode(lorapkt::kTypePairHere, 0, body, sizeof body, raw, sizeof raw);
        CHECK(lorapkt::decode(raw, n, lie) && s.pairs->received(raw, n, -40, w.now));
        CHECK(has(w.get(s), "\"state\":\"free\""));
        w.post(s, "do=cancel");
        CHECK(has(w.api(s, "POST", "do=blink&id=00000007", 400), pending ? "give it up first" : "forget it here first"));
        CHECK(same(pending ? s.store.pending : s.store.pair, key));
    }
}

// A search has the radio: what else needs it says so. And a timer that went
// off in a round holds nothing up once the link is down.
static void oneAtATime() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& s = w.add();
    CHECK(w.pair(s, t) && w.linked(s, t, 20000));
    w.post(s, "do=find");
    for (const char* path : {"/api/cmd", "/api/ota"}) CHECK(has(w.api(s, "POST", "cmd=start&delay=2000", 400, path), "a timer is being paired"));
    w.post(s, "do=cancel");
    CHECK(w.linked(s, t, 5000));
    w.api(s, "POST", "cmd=start&delay=2000", 200, "/api/cmd");
    t.inRound = true;
    w.run(3000);
    CHECK(has(w.api(s, "POST", "do=find", 400), "a race is running"));
    CHECK(s.link->raceHold(w.now));
    w.timers.clear();
    w.run(15000);
    CHECK(s.link->raceHold() && !s.link->raceHold(w.now));
    w.post(s, "do=find");
    w.post(s, "do=cancel");
    w.post(s, "do=forget&alone=1");
    CHECK(has(w.get(s), "\"state\":\"unpaired\""));
}

// The simulator and the pairing have one radio between them: neither starts
// while the other has it, and each says why.
static void besideTheSimulator() {
    Timer t(7), other(8);
    World w;
    w.timers = {&t, &other};
    Set &s = w.add(), &owner = w.add();
    CHECK(w.against(s).empty() && has(w.against(s, true), "own firmware"));
    // Through a whole pairing.
    w.post(s, "do=find");
    CHECK(has(w.against(s), "being paired"));
    CHECK(w.until(s, "\"id\":\"00000007\",\"rssi\"", pairing::kFindMs));
    w.post(s, "do=blink&id=00000007");
    CHECK(has(w.against(s), "being paired"));
    CHECK(w.until(s, "\"step\":\"row\"", 16000) && has(w.against(s), "being paired"));
    w.post(s, "do=add");
    CHECK(has(w.against(s), "being paired"));
    CHECK(w.until(s, "\"step\":\"added\"", 40000) && w.linked(s, t, 20000) && w.against(s).empty());
    // A round only while the timer answers.
    t.inRound = true;
    w.run(3000);
    CHECK(has(w.against(s), "a race is running"));
    w.timers = {&other};
    w.run(15000);
    CHECK(w.against(s).empty());
    t.inRound = false;
    w.timers = {&t, &other};
    CHECK(w.linked(s, t, 20000));
    w.run(3000);
    CHECK(w.against(s).empty());
    // While it is on: nothing of the pair changes, and what needs the link says so.
    const std::string was = w.get(s);
    s.sim = true;
    for (const char* f : {"do=find", "do=blink&id=00000008", "do=add", "do=cancel", "do=cancel&alone=1", "do=owner&name=Bo", "do=name&name=Bo", "do=stop", "do=guest&id=00000008", "do=forget", "do=forget&alone=1"})
        CHECK(has(w.api(s, "POST", f, 503), "\"sim\":true"));
    CHECK(w.get(s) == was && !s.pairs->active() && s.store.owner.empty());
    for (const char* path : {"/api/cmd", "/api/ota", "/api/laps"}) CHECK(has(w.api(s, "POST", "cmd=start&delay=2000", 503, path), "simulator"));
    CHECK(has(w.api(s, "GET", "", 200, "/api/laps"), "\"saved\":"));   // what is copied is here
    CHECK(has(w.api(s, "GET", "", 503, "/api/state"), "\"sim\":true"));
    s.sim = false;
    CHECK(w.linked(s, t, 3000));
    // A friend's round that is stopped, or a timer that is forgotten.
    CHECK(w.pair(owner, other) && w.linked(owner, other, 20000) && w.against(owner).empty());
    CHECK(w.lend(other, s, owner));
    other.inRound = true;
    owner.sim = false;
    CHECK(w.until(owner, "\"by\":", 40000));
    w.post(owner, "do=stop");
    CHECK(has(w.against(owner), "being stopped"));
    CHECK(w.until(owner, "\"guest\":null", 60000) && w.linked(owner, other, 20000) && !other.inRound);
    w.run(1000);
    CHECK(w.against(owner).empty());
    w.post(owner, "do=forget");
    CHECK(has(w.against(owner), "being forgotten"));
    CHECK(w.until(owner, "\"state\":\"unpaired\"", 20000) && w.against(owner).empty());
}

// One that was being added is asked again by itself at a start, also at the
// one that puts the simulator's controller in: the simulator waits.
static void addedAtTheSimulatorsStart() {
    Timer t(7);
    World w;
    Set& s = w.add();
    s.store.pending = stored(7);
    s.start(w.now);
    CHECK(has(w.against(s), "being paired"));
    w.run(40000);
    CHECK(w.against(s).empty() && !s.store.pending.empty());
}

// Ten minutes of simulator: the radio comes back on the pair's channel and
// is never on everybody's, and the timer is there at once.
static void afterTheSimulator() {
    uint32_t worst = 0;
    for (int i = 0; i < 40; ++i) {
        Timer t(7);
        World w;
        w.timers = {&t};
        Set& s = w.add();
        CHECK(w.pair(s, t) && w.linked(s, t, 20000));
        w.run(2000 + rnd() % 1000);
        const uint32_t own = t.khz;
        CHECK(own != pairing::khz(0) && s.khz == own);
        while (s.sending) w.step();   // the station lets a packet out first (main.cpp: simHasBoard)
        s.sim = true;
        s.link->radioLeaves();
        w.now += 600000 + rnd() % 1000;
        w.run(100);
        CHECK(!s.link->linkUp(w.now));
        s.sim = false;
        const uint32_t from = w.now;
        while (!s.link->linkUp(w.now) && w.now - from < 10000) {
            w.step();
            CHECK(s.khz == own);
        }
        if (w.now - from > worst) worst = w.now - from;
        CHECK(w.now - from < 1500 && w.carries(s, t, (uint8_t)(i + 1)));
    }
    printf("  after the simulator: linked within %lu ms, on the pair's channel all the time\n", (unsigned long)worst);
}

// A timer with firmware from before pairing answers no search: said, so the
// page can name the way out. It is on everybody's channel, and hears nothing
// of a paired base station.
static void olderTimer() {
    for (bool paired : {false, true}) {
        Timer t(7), u(8);
        World w;
        w.timers = {&u};
        Set& s = w.add();
        if (paired) CHECK(w.pair(s, u) && w.linked(s, u, 20000));
        w.timers = {&t};
        for (bool older : {false, true, false}) {
            t.older = older;
            w.post(s, "do=find");
            CHECK(has(w.get(s), "\"older\":false"));
            w.run(pairing::kFindMs + pairing::kFindOlderMs);
            CHECK(has(w.get(s), older ? "\"older\":true" : "\"older\":false") && has(w.get(s), "\"found\":[]") == older && has(w.get(s), "\"step\":\"idle\""));
        }
    }
}

// The one in use waits while a timer from before pairing is updated: that one is
// heard then, and each way out of it leads back to the pair, which is not lost.
static void setAside() {
    static const char kWaits[] = "\"aside\":{\"id\":\"00000007\"", kNone[] = "\"aside\":null,", kPaired[] = "\"state\":\"paired\",\"id\":\"00000007\"";
    const uint32_t kAside = 5 * 60000;
    Timer t(7), old(8), third(9);
    World w;
    w.timers = {&t};
    Set& s = w.add();
    CHECK(has(w.api(s, "POST", "do=aside", 400), "no timer is in use"));
    CHECK(w.pair(s, t) && w.linked(s, t, 20000));
    old.older = true;
    w.timers = {&t, &old};
    const Bytes ours = s.store.pair, theirs = t.store.record;
    const auto aside = [&] {
        w.post(s, "do=aside");
        CHECK(has(w.get(s), "\"state\":\"unpaired\",\"id\":null,\"khz\":2482000") && has(w.get(s), kWaits) && has(w.get(s), "\"left_s\":300},"));
        CHECK(has(w.get(s), "\"timers\":[{\"id\":\"00000007\",\"name\":\"\",\"use\":false") && s.store.use == 0);
        CHECK(w.linked(s, old, 30000));
    };
    const auto back = [&] {
        CHECK(has(w.get(s), kPaired) && has(w.get(s), kNone));
        CHECK(s.store.use == 0 && s.store.pair == ours && t.store.record == theirs && w.linked(s, t, 60000));
    };
    // Not in a round, at the simulator or on trial.
    t.inRound = true;
    CHECK(w.linked(s, t, 20000));
    w.run(5000);
    CHECK(has(w.api(s, "POST", "do=aside", 400), "a race is running"));
    t.inRound = false;
    w.run(5000);
    s.sim = true;
    w.post(s, "do=aside", 503);
    s.sim = false, s.trial = true;
    w.post(s, "do=aside", 400);
    s.trial = false;
    back();
    // By hand, by a start of the base station, and by itself.
    aside();
    CHECK(w.carries(s, old, 40) && !t.done[40]);
    w.post(s, "do=use&id=00000007");
    back();
    CHECK(w.carries(s, t, 41) && !old.done[41]);
    aside();
    s.start(w.now);
    back();
    aside();
    w.run(kAside / 2);
    aside();   // again: the whole time anew
    w.run(kAside - 40000);
    CHECK(has(w.get(s), kWaits));
    w.run(41000);
    back();
    // A round on the older one is not cut off.
    aside();
    old.inRound = true;
    w.run(kAside + 10000);
    CHECK(has(w.get(s), kWaits) && s.link->linkUp(w.now));
    old.inRound = false;
    w.run(kAside + 10000);
    back();
    // The simulator takes the board meanwhile, longer than that.
    aside();
    s.sim = true;
    w.run(kAside + 10000);
    CHECK(has(w.get(s), "\"left_s\":0},"));
    s.sim = false;
    w.run(100);
    back();
    // The waiting one cannot be told to forget without being in use. Not
    // reached, it stays the one in use.
    aside();
    w.timers = {&old};
    w.post(s, "do=forget&id=00000007");
    CHECK(w.until(s, "it may still hold the pair", 20000));
    w.timers = {&t, &old};
    back();
    // The older one after its update: found, and added while the pair waits or
    // after it. The power goes at each step of it.
    aside();
    old.older = false;
    old.start(w.now);
    for (const char* at : {"\"step\":\"finding\"", "\"step\":\"exchanging\"", "\"step\":\"row\""}) {
        w.post(s, "do=aside");
        w.post(s, strstr(at, "finding") ? "do=find" : "do=blink&id=00000008");
        CHECK(w.until(s, at, 16000) && has(w.get(s), kWaits));
        s.start(w.now);
        back();
        w.run(pairing::kUnseenMs + 10000);
    }
    w.post(s, "do=aside");
    w.post(s, "do=blink&id=00000008");
    CHECK(w.until(s, "\"step\":\"row\"", 16000));
    w.run(pairing::kTurnMs + 9000);
    w.post(s, "do=add");
    w.until(s, "\"step\":\"adding\"", 5000);
    s.start(w.now);   // its key is stored as pending, and is not lost either
    CHECK(has(w.get(s), kPaired) && has(w.get(s), "\"pending\":\"00000008\"") && s.store.pair == ours);
    w.post(s, "do=add");
    CHECK(w.until(s, "\"step\":\"added\"", 40000) && has(w.get(s), "\"state\":\"paired\",\"id\":\"00000008\"") && w.linked(s, old, 30000));
    w.post(s, "do=use&id=00000007");
    CHECK(w.linked(s, t, 60000) && s.store.pair == ours);
    // Another held one is told to forget meanwhile: the waiting one is in use
    // after it, whether that one answered or not.
    for (bool there : {false, true}) {
        w.timers = there ? std::vector<Timer*>{&t, &old} : std::vector<Timer*>{&t};
        w.post(s, "do=aside");
        w.post(s, "do=forget&id=00000008");
        for (uint32_t end = w.now + 60000; w.now < end && has(w.get(s), "\"step\":\"forgetting\"");) w.run(100);
        back();
        CHECK(has(w.get(s), "\"id\":\"00000008\"") != there);
    }
    // A new one is added while the pair waits: that has its place again.
    w.timers = {&t, &third};
    w.post(s, "do=aside");
    CHECK(w.pair(s, third));
    back();
    CHECK(s.store.places[1].size() && s.crew->of(9));
    w.post(s, "do=use&id=00000009");
    CHECK(w.linked(s, third, 30000));
    // The waiting one is given up here: the other takes its place.
    w.post(s, "do=use&id=00000007");
    w.post(s, "do=aside");
    w.post(s, "do=forget&alone=1&id=00000007");
    CHECK(has(w.get(s), "\"state\":\"paired\",\"id\":\"00000009\"") && has(w.get(s), kNone) && s.store.pair.empty() && w.linked(s, third, 60000));
}

// The found one is taken while the search still asks for older timers.
static void takenAtTheEnd() {
    for (int i = 0; i < 20; ++i) {
        Timer t(7);
        World w;
        w.timers = {&t};
        Set& s = w.add();
        w.post(s, "do=find");
        w.run(pairing::kFindMs + 100 * i);
        CHECK(has(w.get(s), "\"id\":\"00000007\"") && has(w.get(s), "\"step\":\"finding\""));
        w.post(s, "do=blink&id=00000007");
        CHECK(w.until(s, "\"step\":\"row\"", 16000));
        w.post(s, "do=add");
        CHECK(w.until(s, "\"step\":\"added\"", 40000) && w.linked(s, t, 10000) && t.khz != 2482000);
    }
}

// A dongle without a timer beside it uses the timer all the while: what that
// one is answered is not from firmware from before pairing.
static void besideAnother() {
    unsigned found = 0, used = 0;
    for (int i = 0; i < 40; ++i) {
        Timer t(7);
        World w;
        w.timers = {&t};
        Set &a = w.add(), &b = w.add();
        w.run(500 + rnd() % 3000);
        w.post(b, "do=find");
        w.run(pairing::kFindMs);
        used += a.link->linkUp(w.now);
        w.run(pairing::kFindOlderMs);
        CHECK(has(w.get(b), "\"step\":\"idle\"") && has(w.get(b), "\"older\":false"));
        found += has(w.get(b), "\"id\":\"00000007\"");
    }
    CHECK(used > 30);
    printf("  a timer that another dongle has just begun to use is found in %u of 40 searches\n", found);
}

// Just updated and not kept yet: the firmware before knows nothing of a pair,
// so no pair is made, and one it has is used on everybody's channel.
static void onTrial() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& s = w.add();
    t.slots.trial = true;
    t.start(w.now);
    w.post(s, "do=blink&id=00000007");
    CHECK(w.until(s, "\"step\":\"failed\",\"why\":\"it is being updated", 16000) && t.keeper->look(w.now) == pairing::Keeper::Look::None);
    t.slots.trial = false;
    t.start(w.now);
    CHECK(w.pair(s, t) && w.linked(s, t, 20000) && t.khz != 2482000);
    t.slots.trial = true;
    t.start(w.now);
    CHECK(w.linked(s, t, 60000));
    w.run(5000);
    CHECK(t.khz == 2482000 && s.link->linkUp(w.now));
}

// The owner's name reaches a timer that is not in use as well.
static void nameToTheOther() {
    Timer one(7), two(8);
    World w;
    w.timers = {&one, &two};
    Set& s = w.add();
    const auto know = [&](const char* name) {
        for (const uint32_t end = w.now + 60000; w.now < end && (one.store.owner != name || two.store.owner != name);) w.step();
        return one.store.owner == name && two.store.owner == name && s.store.use == 0;
    };
    w.post(s, "do=owner&name=Kim");
    CHECK(w.pair(s, one) && w.linked(s, one, 20000) && w.pair(s, two) && know("Kim"));
    w.post(s, "do=owner&name=Alex");
    CHECK(know("Alex"));
    // One that is off is told when it is back.
    w.timers = {&one};
    w.post(s, "do=owner&name=Bo");
    w.run(60000);
    CHECK(one.store.owner == "Bo" && two.store.owner == "Alex");
    w.timers = {&one, &two};
    CHECK(know("Bo"));
}

// A name the timer cannot store or take now is not lost: told again.
static void nameAgain() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& s = w.add();
    CHECK(w.pair(s, t) && w.linked(s, t, 20000));
    w.run(3000);
    t.store.full = true;
    w.post(s, "do=owner&name=Kim");
    w.run(20000);
    CHECK(t.store.owner.empty());
    t.store.full = false;
    for (uint32_t end = w.now + 90000; w.now < end && t.store.owner.empty();) w.step();
    CHECK(t.store.owner == "Kim");
    t.update(true, w.now);
    CHECK(w.linked(s, t, 20000));
    w.post(s, "do=owner&name=Alex");
    w.run(20000);
    CHECK(t.store.owner == "Kim");
    t.update(false, w.now);
    for (uint32_t end = w.now + 90000; w.now < end && t.store.owner == "Kim";) w.step();
    CHECK(t.store.owner == "Alex");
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
    CHECK(w.pair(s, t) && w.linked(s, t, 20000));
    // Not forgotten here: said, and still held.
    s.store.full = true;
    CHECK(has(w.api(s, "POST", "do=forget&alone=1", 400), "could not store") && has(w.get(s), "\"state\":\"paired\""));
    w.post(s, "do=forget");
    CHECK(w.until(s, "\"why\":\"the base station could not forget the pair\"", 10000) && has(w.get(s), "\"state\":\"paired\"") && !s.store.pair.empty());
    s.store.full = false;
    w.post(s, "do=forget&alone=1");
    CHECK(has(w.get(s), "\"state\":\"unpaired\"") && s.store.pair.empty());
    w.run(62000);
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

// Until an owner hears that a friend has their timer: on a poor link one wait
// in a hundred is longer than two minutes.
static uint32_t wordOfGuestMs(unsigned loss) { return loss ? 600000 : 120000; }

// Used while its owner is away, and theirs again when they press: at once,
// after the round, or in the middle of it.
static void guests(unsigned loss) {
    Timer t(7);
    World w;
    w.timers = {&t};
    w.lossPct = loss;
    Set& a = w.add();
    CHECK(w.pair(a, t) && w.linked(a, t, 20000));
    const Bytes owners = t.store.record;
    Set& b = w.add();
    w.post(a, "do=owner&name=Kim"), w.post(b, "do=owner&name=Alex");
    for (uint32_t end = w.now + 30000; w.now < end && t.store.owner != "Kim";) w.step();
    w.post(a, "do=cancel");   // "added" has been seen
    uint32_t worstTold = 0, worstBack = 0, worstKnown = 0;
    for (int i = 0; i < 8; ++i) {
        CHECK(w.linked(a, t, 30000) && !a.link->visits());
        CHECK(w.lend(t, b, a) && t.visited && b.store.pair.empty() && b.store.pending.empty() && t.store.record == owners);
        CHECK(has(w.get(b), "\"mine\":false,\"owner\":\"Kim\",\"only_own\":null,\"guest\":null,\"owner_seats\":") && b.link->visits());
        CHECK(w.carries(b, t, (uint8_t)(10 + i)) || loss);
        for (uint32_t end = w.now + 60000; w.now < end && strcmp(t.keeper->guestName(), "Alex");) w.step();
        if (!i && !loss) {
            w.post(b, "do=find");
            CHECK(w.until(b, "\"state\":\"mine\",\"no\":null", pairing::kFindMs));   // to use, not to ask for again
            w.post(b, "do=cancel");
            CHECK(w.linked(b, t, 20000) && has(w.api(b, "POST", "do=guest&id=00000007", 400), "has it already"));
            CHECK(has(w.api(b, "POST", "do=stop", 400), "only its owner may"));
            // Only what a friend may, as the timer says too.
            CHECK(has(w.api(b, "POST", "action=start&timer=00000007", 400, "/api/ota"), "only its owner may"));
            for (const char* f : {"cmd=detect&mode=auto", "cmd=off", "cmd=clear", "cmd=name"}) CHECK(has(w.api(b, "POST", f, 400, "/api/cmd"), "only its owner may"));
            w.api(b, "POST", "cmd=start&delay=2000", 200, "/api/cmd");
            w.run(2000);
            CHECK(!b.link->failed(gate::kCmdRaceStart));
            const uint8_t off[1] = {};
            CHECK(b.link->command(gate::kCmdPowerOff, off, sizeof off, w.now, true));
            w.run(6000);
            CHECK(b.link->failed(gate::kCmdPowerOff));
        }
        const bool round = i % 2, forgets = i == 4;
        t.inRound = round;
        if (forgets) {   // done with it
            for (int k = 0; k < 4 && t.keeper->guest() && b.pairs->inUse(); ++k) {
                w.post(b, "do=forget");
                CHECK(has(w.get(b), "\"step_id\":\"00000007\",\"step\":\"forgetting\""));
                for (uint32_t end = w.now + 60000; w.now < end && has(w.get(b), "\"step\":\"forgetting\"");) w.run(100);
            }
            CHECK(has(w.get(b), "\"state\":\"unpaired\"") && has(w.near(b), "\"back\":null") && !has(w.get(b), "\"why\":\""));
            w.run(pairing::kLeaveMs + 1000);
            CHECK(!t.keeper->guest() || loss);
        }
        uint32_t from = w.now;
        a.sim = false;
        if (forgets && t.keeper->guest()) w.post(a, "do=take");   // no word of it came through
        if (round) {
            CHECK(w.until(a, "\"guest\":{\"by\":", wordOfGuestMs(loss)) && !a.link->linkUp(w.now) && !a.link->boot());
            if (w.now - from > worstTold) worstTold = w.now - from;
            CHECK(w.until(a, "\"guest\":{\"by\":\"Alex\",\"round\":true", 60000));
            CHECK(has(w.near(a), "\"start\":false,\"start_why\":\"guest\"") && has(w.near(a), "\"mine\":true"));
            // Its owner can do nothing with it meanwhile but stop the round.
            char out[200];
            size_t len;
            CHECK(a.link->api("POST", "/api/cmd", "cmd=stop", w.now, out, sizeof out, &len) == 400 && strstr(out, "a friend uses the timer"));
            CHECK(has(w.api(a, "POST", "do=forget", 400), "a friend uses the timer") && has(w.api(a, "POST", "action=start&timer=00000007", 400, "/api/ota"), "a friend uses the timer"));
            CHECK(t.keeper->guest() && (loss || w.linked(b, t, 20000)));
            w.run(rnd() % 12000);
            from = w.now;
            if (i % 4 == 1) {
                w.post(a, "do=stop");
                CHECK(has(w.get(a), "\"step_id\":\"00000007\",\"step\":\"stopping\""));
            } else {
                w.post(a, "do=take");
                CHECK(w.until(a, "\"back\":true", 2000) && w.until(a, "\"step\":\"idle\"", 2000));
                w.run(30000);
                CHECK(t.keeper->guest() && t.inRound);
                t.inRound = false;
                from = w.now;
            }
        } else if (!forgets) {
            // Its owner is there again: that alone changes nothing.
            w.run(40000);
            CHECK(t.keeper->guest());
            from = w.now;
            w.post(a, "do=take");
        }
        CHECK(w.linked(a, t, loss ? 120000 : 60000));
        if (w.now - from > worstBack) worstBack = w.now - from;
        CHECK(!t.keeper->guest() && !t.visited && !t.inRound && has(w.get(a), "\"step\":\"idle\"") && has(w.get(a), "\"guest\":null") && has(w.near(a), "\"start\":true,\"start_why\":null"));
        CHECK(w.carries(a, t, (uint8_t)(20 + i)) || loss);
        // The friend's dongle hears so, or finds out while the page is open.
        if (!forgets) {
            CHECK(w.shows(b, "\"timers\":[],\"others\":", 180000) && has(w.near(b), "\"back\":{\"id\":\"00000007\",\"owner\":\"Kim\",\"why\":\"taken\"}}"));
            if (w.now - from > worstKnown) worstKnown = w.now - from;
        }
        CHECK(has(w.get(b), "\"state\":\"unpaired\""));
    }
    printf("  a friend's, %u %% lost: its owner hears of the round within %lu ms, has it back within %lu ms, and the friend knows within %lu ms\n", loss,
           (unsigned long)worstTold, (unsigned long)worstBack, (unsigned long)worstKnown);
    // Nothing of it outlasts a start of either.
    CHECK(w.lend(t, b, a));
    b.start(w.now);
    CHECK(has(w.get(b), "\"timers\":[]") && t.keeper->guest());
    CHECK(w.visit(b, t));   // found again
    t.start(w.now);
    t.visited = false;
    CHECK(!t.keeper->guest() && t.store.record == owners);
    a.sim = false;
    CHECK(w.linked(a, t, 60000));
}

// An owner whose base station is on all the time, and two friends of theirs.
struct Three {
    Timer t{7};
    World w;
    Set &a, &b, &c;
    std::set<uint32_t> flown;   // when, of every pass
    std::map<const Set*, std::string> why;   // why it was lost, as the page of each was told last. It is said for a minute
    explicit Three(unsigned loss) : a(w.add()), b(w.add()), c(w.add()) {
        w.timers = {&t};
        w.lossPct = loss;
        w.post(a, "do=owner&name=Kim"), w.post(b, "do=owner&name=Alex"), w.post(c, "do=owner&name=Robin");
        bool linked = false;   // and again: three that call where unpaired timers are get in each other's way
        for (int i = 0; i < 10 && !linked; ++i) {
            if (i) w.post(a, "do=cancel"), w.run(130000);   // "it was just tried: again in a minute or two"
            linked = w.pair(a, t) && w.linked(a, t, 60000) && t.keeper->paired();
        }
        CHECK(linked);
        for (const uint32_t end = w.now + 60000; w.now < end && t.store.owner != "Kim";) w.step();
        w.post(a, "do=cancel");   // "added" has been seen
    }
    static bool uses(const Set& s) { return s.pairs->inUse() == 7 && !s.link->guest().on; }
    bool has(Set& s) { return uses(s) && s.link->boot() == t.boot && s.link->linkUp(w.now); }
    // One has the timer, and all three know who.
    bool agreed() {
        if (!t.keeper->guest()) return has(a) && !b.pairs->inUse() && !c.pairs->inUse();
        Set& user = has(b) ? b : c;
        Set& other = has(b) ? c : b;
        const base::Link::Guest& g = a.link->guest();
        return has(user) && !other.pairs->inUse() && g.on && g.by == user.store.owner;
    }
    bool pressing() {   // what a press does is not over
        return w.get(b).find("\"step\":\"joining\"") != std::string::npos || w.get(c).find("\"step\":\"joining\"") != std::string::npos;
    }
    // From now on, and how long that took. The pages are open. With one named it
    // is that one's. A base station that is not told finds out when it looks, or
    // gives up as late as the timer does; over_sets.py says how long it takes.
    uint32_t agree(const Set* whose = nullptr) {
        constexpr uint32_t within = pairing::kGuestGoneMs + 60000;
        const uint32_t from = w.now;
        uint32_t since = w.now;
        while (w.now - since < 8000 && w.now - from < within) {
            if (w.now % 1000 == 0) for (Set* s : {&a, &b, &c}) {
                const std::string page = w.near(*s);
                const char kBack[] = "\"back\":{\"id\":\"00000007\",\"owner\":\"Kim\",\"why\":\"";
                const size_t at = page.find(kBack);
                if (at != std::string::npos) why[s] = page.substr(at + sizeof kBack - 1, page.find('"', at + sizeof kBack - 1) - at - sizeof kBack + 1);
            }
            w.step();
            if (!agreed() || pressing() || (whose && !uses(*whose))) since = w.now;
        }
        const bool ok = agreed() && !pressing() && (!whose || uses(*whose)) && w.now - since >= 8000;
        CHECK(ok);
        if (!ok) printf("  who has it: timer guest %d \"%s\", a %s\n  b %s\n  c %s\n", t.keeper->guest(), t.keeper->guestName(), w.near(a).c_str(), w.near(b).c_str(), w.near(c).c_str());
        return since - from;
    }
    void find(Set& s) {
        for (int i = 0; i < 10; ++i) {
            w.post(s, "do=find");
            if (w.until(s, "{\"id\":\"00000007\",\"rssi\":-60,\"state\":\"alone\",\"no\":null", pairing::kFindMs)) return;
        }
        CHECK(false);
    }
    void press(Set& s) { w.post(s, "do=guest&id=00000007"); }
    // Found and pressed, and again if nothing came of it. Their page says so then, and how many are in vain is measured.
    uint32_t gets(Set& s) {
        uint32_t ms = 0;
        why.clear();
        for (int i = 0; i < 4 && !uses(s); ++i) {
            find(s), press(s), ms = agree();
            ++presses;
            if (uses(s)) break;
            ++vain;
            // They had it, but never got through: that was told for a minute.
            CHECK(w.get(s).find("\"step\":\"failed\"") != std::string::npos || !why[&s].empty());
        }
        CHECK(uses(s));
        return ms;
    }
    void fly(unsigned n = 1) {
        while (n--) t.station->addPass(0, w.now, 900), flown.insert(w.now), w.run(30);
    }
    // The owner has every pass there ever was.
    bool all() {
        std::set<uint32_t> at;
        for (uint32_t i = 1; i <= a.link->passCount(); ++i)
            if (const base::StoredPass* p = a.link->pass(i)) at.insert(p->ms);
        return at == flown;
    }
    // On a poor link the older ones take their time: how long is measured (kAllMs).
    bool allWithin(uint32_t ms) {
        const uint32_t from = w.now;
        while (w.now - from < ms && !all()) w.step();
        if (w.now - from > allMs) allMs = w.now - from;
        return all();
    }
    uint32_t allMs = 0;   // the longest wait for them
    unsigned presses = 0, vain = 0;
    static constexpr uint32_t kAllMs = 300000;
};

// Whoever pressed last has it, though its owner's base station is there and
// calls, or another friend has it. One has it, and the others learn who.
static void takenOver(unsigned loss) {
    uint32_t most[4] = {}, allMs = 0;
    unsigned both = 0, presses = 0, vain = 0;
    const auto worst = [&](unsigned k, uint32_t ms) { if (ms > most[k]) most[k] = ms; };
    for (int i = 0; i < 6; ++i) {
        Three x(loss);
        World& w = x.w;
        x.fly(3);
        // While the owner's is there.
        worst(0, x.gets(x.b));
        CHECK(has(w.near(x.a), "\"guest\":{\"by\":\"Alex\",\"round\":false,"));
        x.fly(2);
        // One friend from the other.
        worst(1, x.gets(x.c));
        CHECK(x.why[&x.b] == "other");
        x.fly(2);
        // Its owner, with one press.
        x.why.clear();
        w.post(x.a, "do=take");
        worst(2, x.agree(&x.a));
        CHECK(Three::uses(x.a) && x.why[&x.c] == "taken");
        CHECK(x.allWithin(Three::kAllMs));
        // Both friends at once, or nearly.
        x.find(x.b), x.find(x.c);
        x.press(x.b), w.run(i < 4 ? 0 : rnd() % 3000), x.press(x.c);
        worst(3, x.agree());
        // Two who press in the same moment may be in each other's way until both give up. Then their pages say so.
        if (Three::uses(x.a)) {
            ++both;
            CHECK(has(w.get(x.b), "\"step\":\"failed\"") && has(w.get(x.c), "\"step\":\"failed\""));
            x.gets(x.b);
        }
        x.fly(2);
        // In the round of the one who has it nobody else gets it.
        x.t.inRound = true;
        w.run(1000);   // an answer from before it may be on the air
        Set& other = Three::uses(x.b) ? x.c : x.b;
        w.post(other, "do=find");
        w.run(pairing::kFindMs);
        CHECK(!has(w.get(other), "\"state\":\"alone\""));
        if (has(w.get(other), "\"step\":\"finding\"")) w.post(other, "do=cancel");
        char said[200];
        size_t len;
        other.gate().api("POST", "/api/pair", "do=guest&id=00000007", false, false, w.now, said, sizeof said, &len);   // it may have been heard just before the round
        w.run(40000);
        CHECK(has(w.get(other), "\"step\":\"failed\"") || has(said, "\"ok\":false"));
        // The owner's and the friend's polls may have met a few times in a row just now.
        for (const uint32_t end = w.now + 20000; w.now < end && !x.agreed() && !loss;) w.step();
        CHECK(x.agreed() || loss);
        x.t.inRound = false;
        w.post(x.a, "do=take");
        x.agree(&x.a);
        CHECK(Three::uses(x.a) && x.allWithin(Three::kAllMs) && !x.t.station->dropped());
        presses += x.presses, vain += x.vain, allMs = x.allMs > allMs ? x.allMs : allMs;
    }
    if (overSets) {
        printf("figure|pressed in vain, %u %% lost: of a hundred|%.1f\n", loss, 100. * vain / presses);
        printf("figure|taken back, %u %% lost: its owner has every pass, s|%.1f\n", loss, allMs / 1000.);
        printf("figure|taken over, %u %% lost: all know, s|%.1f\n", loss, most[0] / 1000.);
        printf("figure|taken over from another friend, %u %% lost: all know, s|%.1f\n", loss, most[1] / 1000.);
        printf("figure|taken back, %u %% lost: all know, s|%.1f\n", loss, most[2] / 1000.);
        printf("figure|two at once, %u %% lost: neither has it, of 6|%u\n", loss, both);
    }
    printf("  taken over beside its owner, %u %% lost: all know within %.1f s, from another friend %.1f s, by its owner %.1f s, by two at once %.1f s, neither %u of 6 times\n", loss, most[0] / 1000., most[1] / 1000.,
           most[2] / 1000., most[3] / 1000., both);
}

// The answer that says that a friend has it is lost, so often in a row. The
// timer has it then, and their base station asks until it knows, or gives up:
// then it is their guest's no more either.
static void takeOverUnheard() {
    for (const unsigned lose : {1u, 2u, 4u, 1000u}) {
        Three x(0);
        World& w = x.w;
        x.find(x.b);
        unsigned lost = 0;
        w.drops = [&](const World::Packet& p) { return p.sender >= 100 && p.data[2] == lorapkt::kTypePairDone && lost < lose && ++lost; };
        x.press(x.b);
        const uint32_t ms = x.agree();
        printf("  taken over with the answer lost %u times: all know after %.1f s\n", lost, ms / 1000.);
        CHECK(lost && Three::uses(x.a) == (lose == 1000));
        if (lose == 1000) CHECK(has(w.get(x.b), "\"step\":\"failed\""));
        // The word that it is not theirs any more is lost: they look for it.
        if (lose == 1000) continue;
        x.fly(4);
        w.drops = [&](const World::Packet& p) { return p.sender >= 100 && x.t.keeper->back() + !x.t.keeper->guest() && p.khz == x.b.khz && x.b.pairs->inUse() && p.data[2] == lorapkt::kTypeGateLent; };
        w.post(x.a, "do=take");
        x.agree(&x.a);
        CHECK(Three::uses(x.a) && has(w.near(x.b), "\"why\":\"taken\"") && x.allWithin(Three::kAllMs));
    }
}

// Once it is theirs it is called at once, with no look around on other
// channels first. One that nobody gets through to goes back by itself, and
// their page does not say that its owner took it.
static void neverMet() {
    for (const bool blocked : {false, true}) {
        Three x(0);
        World& w = x.w;
        x.find(x.b), x.press(x.b);
        for (const uint32_t end = w.now + 30000; w.now < end && !x.b.pairs->inUse(); w.step()) w.near(x.b);
        CHECK(x.b.pairs->inUse() == 7);
        const uint32_t from = w.now;
        if (blocked) w.drops = [&](const World::Packet& p) { return p.sender == 1; };
        while (w.now - from < 60000 && !(blocked ? !x.t.keeper->guest() : x.b.link->boot() && x.b.link->linkUp(w.now))) w.near(x.b), w.step();
        if (!blocked) {
            printf("  a friend's timer answers %.1f s after it is theirs\n", (w.now - from) / 1000.);
            CHECK(w.now - from < 3000);
            continue;
        }
        w.drops = nullptr;
        for (const uint32_t end = w.now + 240000; w.now < end && x.b.pairs->inUse(); w.step()) w.near(x.b);   // it is heard when its owner is not
        CHECK(has(w.near(x.b), "\"back\":{\"id\":\"00000007\",\"owner\":\"Kim\",\"why\":\"silent\"}"));
    }
}

// The timer starts again in the middle of a friend's round.
static void restartInTheirRound() {
    Three x(0);
    World& w = x.w;
    x.find(x.b), x.press(x.b), x.agree();
    x.t.inRound = true;
    x.fly(3), w.run(3000);
    x.t.inRound = x.t.visited = false;
    x.flown.clear();   // they are in its memory only
    x.t.start(w.now);
    x.agree();
    CHECK(Three::uses(x.a) && has(w.near(x.b), "\"back\":{\"id\":\"00000007\",\"owner\":\"Kim\",\"why\":\"restart\"}"));
    // The next one is told anew, even within a minute and for the same reason.
    x.find(x.b), x.press(x.b);
    CHECK(w.until(x.b, "\"mine\":false", 60000) && has(w.near(x.b), "\"back\":null"));
}

// More passes under friends than the timer keeps: the newest are its owner's,
// and how many are gone is counted.
static void manyUnderFriends() {
    Three x(0);
    World& w = x.w;
    x.fly(5);
    CHECK(x.allWithin(20000));
    x.find(x.b), x.press(x.b), x.agree();
    x.flown.clear();
    x.fly(gate::Station::kKept - 6);
    w.run(20000);
    x.find(x.c), x.press(x.c), x.agree();
    x.fly(6);
    w.post(x.a, "do=take"), x.agree(&x.a);
    std::set<uint32_t> at;
    const auto from = [&] {
        at.clear();
        for (uint32_t i = 1; i <= x.a.link->passCount(); ++i)
            if (const base::StoredPass* p = x.a.link->pass(i))
                if (p->ms >= *x.flown.begin()) at.insert(p->ms);
        return at == x.flown;
    };
    // 250 passes take half a minute, and twice that beside two others who call.
    for (const uint32_t end = w.now + 120000; w.now < end && !from();) w.run(100);
    CHECK(from() && !x.t.station->dropped());
    w.run(5000);   // the timer has heard that all of them came, or it counts the last one as gone below
    x.find(x.b), x.press(x.b), x.agree();
    x.flown.clear();
    x.fly(gate::Station::kKept + 20);
    w.post(x.a, "do=take"), x.agree(&x.a);
    for (int i = 0; i < 20; ++i) x.flown.erase(x.flown.begin());
    for (const uint32_t end = w.now + 120000; w.now < end && !from();) w.run(100);
    CHECK(from() && x.t.station->dropped() == 20);
}

// Its owner keeps it to themselves, and changes their mind.
static void onlyOwn(unsigned loss) {
    Three x(loss);
    World& w = x.w;
    const auto stored = [&](bool on) {
        for (const uint32_t end = w.now + 60000; w.now < end && x.t.keeper->onlyOwn() != on;) w.step();
        return x.t.keeper->onlyOwn() == on && x.t.store.onlyOwn == on;
    };
    CHECK(has(w.get(x.a), "\"only_own\":false}") && w.until(x.a, "\"owner\":\"\",\"only_own\":false", 20000));
    // While a friend has it out of its owner's reach: they keep it until it is heard.
    x.gets(x.b);
    w.post(x.a, "do=only&on=1");
    CHECK(x.a.store.onlyOwn && has(w.get(x.a), "\"only_own\":true}"));
    x.agree(&x.a);
    CHECK(Three::uses(x.a) && stored(true) && w.until(x.a, "\"owner\":\"\",\"only_own\":true", 60000));
    const auto refused = [&] { return w.until(x.b, "\"state\":\"busy\",\"no\":\"its owner lets nobody else use it\"", 2 * pairing::kFindMs); };
    bool seen = false;
    for (int i = 0; i < 4 && !seen; ++i) w.post(x.b, "do=find"), seen = refused();   // a search beside a link in use may miss it
    CHECK(seen);
    CHECK(has(w.near(x.b), "\"alone\":false,\"why\":\"own\"") && has(w.api(x.b, "POST", "do=guest&id=00000007", 400), "lets nobody else use it"));
    w.post(x.b, "do=cancel");
    // Both ways, and over a start of either.
    CHECK(has(w.api(x.a, "POST", "do=guest&id=00000009", 400), "keeps to its own timers") && has(w.near(x.a), "\"others\":[]"));
    x.a.start(w.now), x.t.start(w.now);
    CHECK(w.linked(x.a, x.t, 60000) && x.t.keeper->onlyOwn() && has(w.get(x.a), "\"only_own\":true}"));
    w.post(x.a, "do=only&on=2", 400), w.post(x.a, "do=only", 400);
    x.a.store.full = true;
    w.post(x.a, "do=only&on=0", 400);
    x.a.store.full = false;
    CHECK(has(w.get(x.a), "\"only_own\":true}"));
    w.post(x.a, "do=only&on=0");
    CHECK(stored(false));
    x.gets(x.b);
}

// Anything at any time: a press by either friend, its owner's, rounds, passes,
// starts. Once that is over one has it and all three know, and its owner has
// every pass since the timer's last start.
static void anythingGoes(unsigned loss) {
    uint32_t most = 0, all = 0;
    unsigned had[3] = {};
    for (int i = 0; i < 4; ++i) {
        Three x(loss);
        World& w = x.w;
        for (int k = 0; k < 40; ++k) {
            Set& s = rnd() % 2 ? x.b : x.c;
            char said[16384];
            size_t len;
            const auto ask = [&](Set& to, const char* form) { to.gate().api("POST", "/api/pair", form, false, false, w.now, said, sizeof said, &len); };
            switch (rnd() % 10) {
            case 0: case 1: ask(s, "do=find"); break;
            case 2: case 3: case 4: ask(s, "do=guest&id=00000007"); break;
            case 5: ask(x.a, rnd() % 2 ? "do=take" : "do=stop"); break;
            case 6: x.t.inRound = !x.t.inRound; break;
            case 7: case 8: x.fly(1 + rnd() % 4); break;
            case 9:
                if (rnd() % 4 == 0) x.flown.clear(), x.a.link->passCount(), x.t.inRound = x.t.visited = false, x.t.start(w.now);
                break;
            }
            for (const uint32_t end = w.now + rnd() % 12000; w.now < end; w.step())
                if (w.now % 1000 == 0) for (Set* to : {&x.a, &x.b, &x.c}) w.near(*to);
        }
        x.t.inRound = false;
        const uint32_t ms = x.agree();
        if (ms > most) most = ms;
        ++had[Three::uses(x.a) ? 0 : Three::uses(x.b) ? 1 : 2];
        // Its owner's last press may still be on its way: no other is taken meanwhile.
        for (const uint32_t end = w.now + 70000; w.now < end && has(w.get(x.a), "\"step\":\"stopping\"");) w.step();
        if (!Three::uses(x.a)) w.post(x.a, "do=take"), x.agree(&x.a);
        CHECK(Three::uses(x.a) && x.has(x.a));
        const auto everyOne = [&] {
            std::set<uint32_t> at;
            for (uint32_t n = 1; n <= x.a.link->passCount(); ++n)
                if (const base::StoredPass* p = x.a.link->pass(n)) at.insert(p->ms);
            for (uint32_t t : x.flown) if (!at.count(t)) return false;
            return true;
        };
        const uint32_t over = w.now;
        while (w.now - over < Three::kAllMs && !everyOne()) w.step();
        if (w.now - over > all) all = w.now - over;
        CHECK(everyOne());
    }
    if (overSets) printf("figure|anything at any time, %u %% lost: all know, s|%.1f\n", loss, most / 1000.);
    if (overSets) printf("figure|anything at any time, %u %% lost: its owner has every pass, s|%.1f\n", loss, all / 1000.);
    printf("  anything at any time, %u %% lost: all know who has it %.1f s after it is over; its owner %u, a friend %u and %u\n", loss, most / 1000., had[0], had[1], had[2]);
}

// Friends' timers near are found by themselves, while the page is open and none
// of its own answers, and are gone when their owner takes them back.
static void friendsNear(unsigned loss) {
    Timer t(7), u(8);
    World w;
    w.lossPct = loss;
    w.timers = {&t, &u};
    Set &a = w.add(), &b = w.add();
    w.post(a, "do=owner&name=Kim");
    const auto added = [&](Set& s, Timer& is) {
        for (int i = 0; i < 4; ++i) {
            if (i) w.post(s, "do=cancel"), w.run(130000);
            if (w.pair(s, is) && w.linked(s, is, 60000)) return true;
        }
        return false;
    };
    CHECK(added(a, t) && added(b, u));
    for (uint32_t end = w.now + 60000; w.now < end && t.store.owner != "Kim";) w.step();
    w.post(b, "do=cancel");   // "added" has been seen
    // Its own answers: never looked for.
    unsigned looked = 0;
    const auto watch = [&](uint32_t ms, bool open) {
        looked = 0;
        for (const uint32_t end = w.now + ms; w.now < end; w.step()) {
            if (open && w.now % 1000 == 0) w.near(b);
            looked += b.pairs->active();
        }
    };
    watch(120000, true);
    CHECK(loss || (!looked && has(w.near(b), "\"others\":[],\"back\":null}")));
    // It is off, and nobody has the page open: neither.
    w.run(60000);
    w.timers = {&t};
    w.run(20000);
    watch(60000, false);
    CHECK(!looked);
    CHECK(w.shows(b, "\"others\":[{\"id\":\"00000007\",\"owner\":\"Kim\",\"alone\":true,\"why\":null,\"guest\":false,\"flew_s\":null,\"rssi\":-60,\"age_s\":", 200000));
    watch(300000, true);
    printf("  friends' timers, %u %% lost: looked for %.0f %% of the time\n", loss, looked / 3000.);
    CHECK(looked > 300000 / 15 && looked < 300000 / 5 * 2);
    // The simulator and the page's own search do not wait for a look.
    while (!b.pairs->active()) w.near(b), w.step();
    CHECK(!b.pairs->busy() && w.against(b).empty() && has(w.get(b), "\"step\":\"idle\""));
    w.post(b, "do=find");
    CHECK(b.pairs->busy() && has(w.get(b), "\"step_id\":null,\"step\":\"finding\""));
    w.post(b, "do=cancel");
    // Its owner flew a moment before: said, and in nobody's way.
    t.station->addPass(0, w.now, 900);
    w.leaves(a);
    const uint32_t flew = w.now;
    bool said = false;
    for (const uint32_t end = w.now + 300000; w.now < end && !said; w.run(1000)) {
        const std::string now = w.near(b);
        const char kAlone[] = "\"alone\":true,\"why\":null,\"guest\":false,\"flew_s\":";
        const size_t at = now.find(kAlone);
        const int s = at == std::string::npos ? -1 : atoi(now.c_str() + at + sizeof kAlone - 1);
        said = s >= 10 && abs(s - (int)((w.now - flew) / 1000)) <= 5;
    }
    CHECK(said);
    // One press, and it is in use; its own is back in use when that is over.
    w.post(b, "do=guest&id=00000007");
    CHECK(w.linked(b, t, 40000) && b.store.use == 0 && b.khz == t.khz);
    CHECK(has(w.near(b), "\"use\":true,") && has(w.near(b), "\"mine\":false,\"owner\":\"Kim\",\"guest\":null,\"owner_seats\":") && has(w.near(b), ",\"start\":true,\"start_why\":null,\"board\":null,\"up\":true"));
    CHECK(has(w.near(b), "\"others\":[],\"back\":null}"));
    // Its own comes on: held beside it, chosen by hand, and not moved to the friend's channel.
    const uint32_t own = u.khz;
    w.timers = {&t, &u};
    w.post(b, "do=use&id=00000008");
    CHECK(w.linked(b, u, 60000));
    w.run(120000);
    CHECK(u.khz == own && b.link->boot() == u.boot && has(w.near(b), "{\"id\":\"00000007\""));
    w.post(b, "do=use&id=00000007");
    CHECK(b.store.use == 0);   // not stored
    w.run(5000);
    if (!t.keeper->guest() || !b.link->linkUp(w.now)) CHECK(w.visit(b, t));
    w.takes(a);
    bool same = false;   // in one answer
    for (const uint32_t end = w.now + 200000; w.now < end && !same; w.run(100)) {
        const std::string now = w.near(b);
        const bool back = has(now, "\"back\":{\"id\":\"00000007\",\"owner\":\"Kim\",\"why\":\"taken\"}}");
        same = back && has(now, "{\"id\":\"00000008\",\"name\":\"\",\"use\":true");
        CHECK(same == back);
    }
    CHECK(same && w.linked(a, t, 60000) && w.linked(b, u, 60000));
    w.run(61000);
    CHECK(has(w.near(b), "\"back\":null}"));
    // Silent for as long as the timer keeps its guest: gone, and it says why.
    w.timers = {&t};
    CHECK(w.lend(t, b, a));
    w.timers.clear();
    w.run(pairing::kGuestGoneMs - 60000);
    CHECK(has(w.get(b), "{\"id\":\"00000007\",\"name\""));
    w.run(90000);   // the link counts as up for a while yet
    CHECK(!has(w.get(b), "{\"id\":\"00000007\",\"name\"") && has(w.near(b), "\"why\":\"silent\"}}") && b.pairs->inUse() == 8);
}

// What a search hears of older firmware, and one timer more than there is room for.
static void notToBeUsed() {
    World w;
    Set& s = w.add();
    const auto here = [&](uint32_t id, bool knowsGuests, pairing::No no, uint16_t flewS) {
        uint8_t body[18] = {(uint8_t)id, (uint8_t)(id >> 8), 0, 0, 0x80 | (uint8_t)pairing::No::Paired, 'K', 'i', 'm', 0, (uint8_t)no, (uint8_t)flewS, (uint8_t)(flewS >> 8)};
        uint8_t raw[sx::kMaxPayload];
        const size_t n = lorapkt::encode(lorapkt::kTypePairHere, 0, body, knowsGuests ? 14 : 8, raw, sizeof raw);
        CHECK(s.pairs->received(raw, n, -40, w.now));
        w.run(1);
    };
    w.post(s, "do=find");
    here(1, false, pairing::No::None, 0);
    here(2, true, pairing::No::Own, 0);
    here(3, true, pairing::No::Round, 0);
    here(4, true, pairing::No::Trial, 0);
    here(5, true, pairing::No::None, 20);
    CHECK(has(w.get(s), "\"state\":\"busy\",\"no\":\"its firmware is too old") && has(w.get(s), "\"state\":\"busy\",\"no\":\"its owner lets nobody else use it\"") && has(w.get(s), "\"state\":\"alone\",\"no\":null"));
    w.post(s, "do=cancel");
    const std::string all = w.near(s);
    for (const char* k : {"{\"id\":\"00000001\",\"owner\":\"Kim\",\"alone\":false,\"why\":\"old\"", "{\"id\":\"00000002\",\"owner\":\"Kim\",\"alone\":false,\"why\":\"own\"",
                          "{\"id\":\"00000003\",\"owner\":\"Kim\",\"alone\":false,\"why\":\"round\"", "{\"id\":\"00000004\",\"owner\":\"Kim\",\"alone\":false,\"why\":\"update\"",
                          "{\"id\":\"00000005\",\"owner\":\"Kim\",\"alone\":true,\"why\":null,\"guest\":false,\"flew_s\":20"}) CHECK(has(all, k));
    CHECK(has(w.api(s, "POST", "do=guest&id=00000001", 400), "too old") && has(w.api(s, "POST", "do=guest&id=00000002", 400), "lets nobody else use it") &&
          has(w.api(s, "POST", "do=guest&id=00000006", 400), "not heard lately"));
    w.run(21000);
    CHECK(has(w.near(s), "{\"id\":\"00000005\",\"owner\":\"Kim\",\"alone\":true,\"why\":null,\"guest\":false,\"flew_s\":41"));
    w.run(100000);
    CHECK(has(w.near(s), "\"others\":[],"));
    // Nobody answers.
    w.post(s, "do=find"), here(5, true, pairing::No::None, 0);
    w.post(s, "do=guest&id=00000005");
    CHECK(has(w.api(s, "POST", "do=guest&id=00000005", 400), "still being added") && w.until(s, "\"step_id\":\"00000005\",\"step\":\"failed\",\"why\":\"the timer does not answer\"", 20000));
    CHECK(has(w.get(s), "\"timers\":[]") && has(w.get(s), "\"pending\":null"));
    for (unsigned k = 0; k < base::Pairs::kTimers; ++k) s.store.places[k] = stored(0x100 + k);
    s.start(w.now);
    w.post(s, "do=find"), here(5, true, pairing::No::None, 0);
    CHECK(has(w.api(s, "POST", "do=guest&id=00000005", 400), "eight timers"));
}

// A timer with firmware from before guests is lent until it is told otherwise:
// its owner's base station does that by itself, once no round runs there.
static void lentByOlder() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set &a = w.add(), &b = w.add();
    CHECK(w.pair(a, t) && w.linked(a, t, 20000) && w.lend(t, b, a));
    t.loan = t.inRound = true;
    a.sim = false;
    CHECK(w.until(a, "\"round\":true", 60000));
    w.run(60000);
    CHECK(t.keeper->guest() && a.link->taking() == base::Link::Take::No);
    t.inRound = false;
    const uint32_t from = w.now;
    CHECK(w.linked(a, t, 120000) && !t.keeper->guest() && w.now - from > 9000);
    printf("  lent by firmware from before guests: back %lu s after the round\n", (unsigned long)((w.now - from) / 1000));
}

// A guest's commands had numbers too. Its owner's first one after that is
// carried out, also when the timer has just had the number it would have got.
static void numbersAfterAGuest() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& a = w.add();
    CHECK(w.pair(a, t) && w.linked(a, t, 20000) && w.carries(a, t, 40));
    Set& b = w.add();
    w.run(62000);
    const uint8_t next = t.number == 255 ? 1 : t.number + 1;   // its owner's
    CHECK(w.lend(t, b, a));
    w.run(5000);
    const uint8_t cmd[7] = {0, 1, 0x1A, 41, 0x84, 0x03, 255};
    int gave = 0;
    for (; gave < 600 && (!gave || t.number != next); ++gave) {
        CHECK(b.link->command(gate::kCmdSetSlot, cmd, sizeof cmd, w.now, true));
        for (uint32_t end = w.now + 5000; w.now < end && b.link->pendingCommands();) w.step();
    }
    CHECK(gave < 600 && t.number == next);
    w.takes(a);
    // One waits when the timer is back, as a LapRF program's do.
    const uint8_t waits[7] = {0, 1, 0x1A, 42, 0x84, 0x03, 255};
    uint32_t since = w.now;
    const auto give = [&] { since = w.now; CHECK(a.link->command(gate::kCmdSetSlot, waits, sizeof waits, w.now)); };
    for (uint32_t end = w.now + 60000; w.now < end && (!a.link->boot() || t.keeper->guest()); w.step())
        if (!a.link->pendingCommands()) give();
    if (w.now - since > base::kCmdExpireMs - 1000) give();   // that one is given up just now
    w.run(6000);
    CHECK(t.done[42] >= 1);
}

// What a base station holds: when the passes were, and the rounds' numbers.
static std::string holds(Set& s) {
    std::set<uint32_t> at;
    for (uint32_t i = 1; i <= s.link->passCount(); ++i)
        if (const base::StoredPass* p = s.link->pass(i)) at.insert(p->ms);
    std::string r;
    for (uint32_t ms : at) r += std::to_string(ms) + " ";
    r += "|";
    for (unsigned i = 0; i < s.link->roundCount(); ++i) r += " " + std::to_string(s.link->round(i).n);
    return r;
}
// What a timer has flown from there on, the same way.
static std::string flown(Timer& t, unsigned fromRound, unsigned toRound) {
    std::string r;
    for (unsigned i = fromRound; i < toRound; ++i)
        for (uint32_t ms = t.rounds[i].startMs; ms < t.rounds[i].endMs; ++ms) r += std::to_string(ms) + " ";
    r += "|";
    for (unsigned i = fromRound; i < toRound; ++i) r += " " + std::to_string(t.rounds[i].n);
    return r;
}

// Laps from before a guest are not theirs to see, nor the next guest's those
// of the one before. Its owner has all of them afterwards.
static void lapsAndGuests() {
    for (const bool heard : {true, false}) {   // whether the owner's had the laps before it left
        Timer t(7);
        World w;
        w.timers = {&t};
        Set &a = w.add(), &b = w.add(), &c = w.add();
        CHECK(w.pair(a, t) && w.linked(a, t, 20000));
        w.run(3000);
        const auto same = [&](Set& s, unsigned from, unsigned to) {
            const std::string want = flown(t, from, to);
            w.run(20000);
            for (uint32_t end = w.now + 20000; w.now < end && holds(s) != want;) w.run(100);
            const std::string is = holds(s);
            CHECK(is == want);
            if (is != want) printf("  holds %s\n  not   %s\n", is.c_str(), want.c_str());
        };
        t.fly(5, w.now), w.run(1000), t.fly(30, w.now);
        same(a, 0, 2);
        if (!heard) w.leaves(a);
        t.fly(7, w.now);
        if (heard) same(a, 0, 3);
        CHECK(w.lend(t, b, a));
        same(b, 3, 3);
        t.fly(4, w.now), w.run(1000), t.fly(3, w.now);
        same(b, 3, 5);
        w.leaves(b);   // straight from one to the other
        w.run(62000);
        CHECK(w.visit(c, t));
        same(c, 5, 5);
        t.fly(2, w.now);
        w.takes(a);   // it waits until the guest has them, which holds them until it hears that it is over
        std::string had;
        for (const uint32_t end = w.now + 60000; w.now < end && c.pairs->inUse(); w.step()) had = holds(c);
        CHECK(had == flown(t, 5, 6) && has(w.near(c), "\"back\":{"));
        CHECK(w.linked(a, t, 60000) && !t.keeper->guest());
        same(a, 0, 6);
        t.fly(3, w.now);
        same(a, 0, 7);
        CHECK(!t.station->dropped());
    }
}

// Passes its owner has not had count as such after a guest too, with the
// guest's: a restart for an update waits for them.
static void unsentOverAGuest() {
    gate::Station s(gate::kDefaultNet, 5);
    const auto ack = [&](uint16_t id) {
        gate::Poll p;
        p.net = gate::kDefaultNet, p.boot = 5, p.ack = id;
        s.accept(p);
    };
    const auto add = [&](unsigned n) { while (n--) s.addPass(0, 0, 0); };
    add(5), ack(3);
    CHECK(s.unsent() == 2);
    s.serve(true);
    CHECK(s.unsent() == 0 && s.waiting() == 0);
    add(4);
    CHECK(s.unsent() == 4);
    ack(9);
    CHECK(s.unsent() == 0);
    s.serve(false);
    CHECK(s.unsent() == 6 && s.waiting() == 9);
    // More than it keeps: the oldest are gone, for the guest as well.
    ack(9), s.serve(true), add(gate::Station::kKept + 10);
    CHECK(s.waiting() == gate::Station::kKept && s.dropped() == 10);
    s.serve(false);
    CHECK(s.unsent() == gate::Station::kKept && s.waiting() == gate::Station::kKept);
}

static std::string idText(uint32_t id) { return World::text(id); }

// The laps saved on the timer: copied, told, forgotten in both, and only its
// owner's.
static void savedLaps(unsigned loss) {
    Timer t(7);
    FakeFlash flash(32);
    laps::Store store;
    CHECK(store.begin(flash, 40));
    while (store.wantsErase(4)) CHECK(store.eraseOne());
    uint16_t n = 0;
    auto fly = [&](unsigned count) {
        for (; count--; ) {
            ++n;
            CHECK(store.write(laps::passRecord(t.boot, n, 2, n * 1000u, 900, 5806)) == laps::Store::Wrote::Yes);
        }
    };
    fly(100);
    World w;
    w.timers = {&t};
    w.lossPct = loss;
    Set& a = w.add();
    const auto get = [&](Set& s, const char* form) { return w.api(s, "GET", form, 200, "/api/laps"); };
    const auto post = [&](Set& s, const std::string& form, int want) { return w.api(s, "POST", form, want, "/api/laps"); };
    const auto until = [&](Set& s, const char* text, uint32_t ms) {
        for (const uint32_t end = w.now + ms; w.now < end; w.run(100))
            if (has(get(s, ""), text)) return true;
        return printf("  not \"%s\": %s\n", text, get(s, "").c_str()), false;
    };
    CHECK(w.pair(a, t) && w.linked(a, t, 30000));
    // An older timer has none: said so, and nothing is asked.
    w.run(120000);
    const std::string whose = "&timer=" + idText(t.id);
    CHECK(has(get(a, ""), ("{\"timer_id\":\"" + idText(t.id) + "\",\"saved\":{\"works\":true,\"laps\":0,").c_str()) && has(get(a, ""), "\"all\":false,\"clearing\":false,\"area\":0,\"newest\":0}}"));
    CHECK(has(post(a, "clear=5&area=0" + whose, 400), "the timer saves no laps"));
    // Asked all the same: refused once, and not asked again and again.
    for (const uint8_t cmd : {gate::kCmdGetSaved, gate::kCmdGetModes}) {
        const uint8_t newest4[4] = {};
        CHECK(a.link->command(cmd, newest4, sizeof newest4, w.now, true) && a.link->pendingCommands());
        w.run(loss ? 9000 : 2500);
        CHECK(!a.link->pendingCommands() && a.link->failed(cmd));
    }
    t.laps = &store;
    t.notNow = 3;
    // It says that it has them before they are read: how many are not known.
    std::string why;
    for (const uint32_t end = w.now + 60000; w.now < end && !has(why, "not read yet"); w.run(100)) why = post(a, "clear=5&area=0" + whose, 400);
    CHECK(has(why, "the timer's laps are not read yet"));
    CHECK(until(a, "\"laps\":100,\"all\":true,\"clearing\":false,\"area\":41,", 300000));
    const std::string newest = get(a, "before=0");
    char text[80];
    snprintf(text, sizeof text, "\"laps\":[{\"at\":%lu,\"boot\":%u,\"n\":100,", (unsigned long)store.newest(), t.boot);
    CHECK(has(newest, text) && has(newest, "\"n\":61,") && !has(newest, "\"n\":60,") && has(newest, "\"more\":true") && !has(newest, "gap"));
    // Not one of them has come out as a pass.
    CHECK(!a.link->passCount() && !has(w.api(a, "GET", "", 200, "/api/state"), "\"peak\":900"));
    snprintf(text, sizeof text, "clear=%lu&area=41%s", (unsigned long)store.newest() + 1, whose.c_str());
    CHECK(has(post(a, text, 400), "newer than any here") && has(get(a, ""), "\"clearing\":false"));
    // Of another area, or without saying whose: nothing is forgotten.
    snprintf(text, sizeof text, "clear=%lu&area=40%s", (unsigned long)store.newest(), whose.c_str());
    CHECK(has(post(a, text, 400), "saved laps anew") && has(get(a, ""), "\"clearing\":false"));
    CHECK(has(post(a, "clear=5" + whose, 400), "need clear=<newest>&area=<area>") && has(post(a, "clear=5&area=41", 400), "need timer=<id>"));
    // Those the page saw go, one flown since stays.
    snprintf(text, sizeof text, "clear=%lu&area=41%s", (unsigned long)store.newest(), whose.c_str());
    fly(1);
    t.inRound = true;
    w.run(loss ? 30000 : 6000);   // until it is known here
    // With packets lost the timer may just then not answer: that is said instead.
    const auto clear = [&](const char* want) {
        std::string said;
        for (const uint32_t end = w.now + (loss ? 60000 : 1); w.now < end && !has(said, want); w.run(100)) {
            char out[200];
            size_t len = 0;
            a.gate().api("POST", "/api/laps", text, a.trial, a.sim, w.now, out, sizeof out, &len);
            said.assign(out, len);
            CHECK(!t.inRound || !has(said, "true"));
            if (has(said, want)) return true;
        }
        return false;
    };
    CHECK(clear("a round is staged or runs"));
    t.inRound = false;
    w.run(6000);
    CHECK(clear("\"ok\":true") && has(get(a, ""), "\"clearing\":true"));
    const uint32_t from = w.now;
    CHECK(until(a, "\"laps\":1,", 60000) && store.clearing() && has(get(a, ""), "\"clearing\":true"));
    const uint32_t gone = w.now - from;
    while (store.clearing()) CHECK(store.wipeSome());
    CHECK(until(a, "\"laps\":1,\"all\":true,\"clearing\":false,", 120000));
    if (!loss) printf("  saved laps: forgotten at the base station %u ms after the page asked\n", gone);
    CHECK(store.passes() == 1 && !has(get(a, "before=0"), "\"n\":100,") && has(get(a, "before=0"), "\"n\":101,"));
    // It starts again without the timer: they are still here.
    fly(20);
    CHECK(until(a, "\"laps\":21,\"all\":true", 120000));
    a.start(w.now);
    CHECK(has(get(a, ""), "\"laps\":21,\"all\":false") && has(get(a, "before=0"), "\"n\":121,"));
    CHECK(has(post(a, "clear=5&area=41" + whose, 400), "does not answer"));
    CHECK(until(a, "\"laps\":21,\"all\":true", 120000));
    // A guest gets none of them, and cannot forget them either.
    Set& b = w.add();
    CHECK(w.lend(t, b, a));
    w.run(120000);
    CHECK(has(get(b, ""), "\"laps\":0,\"all\":false") && has(post(b, text, 400), "only its owner may"));
    uint8_t args[gate::kClearSavedArgs];   // nor by a base station that asks all the same
    gate::clearSavedArgs(store.area(), store.newest(), args);
    CHECK(b.link->command(gate::kCmdClearSaved, args, sizeof args, w.now, true));
    w.run(loss ? 20000 : 8000);
    CHECK(store.passes() == 21 && b.link->failed(gate::kCmdClearSaved));
    t.inRound = true;
    a.sim = false;
    CHECK(w.until(a, "\"guest\":{", wordOfGuestMs(loss)));
    CHECK(has(get(a, ""), "\"laps\":21,") && has(post(a, text, 400), "a friend uses the timer"));
}

// A pass is on the channel its seat had then. After a start of the base
// station that is on the timer's flash alone, and not known until it is read.
static void channelsThen(unsigned loss) {
    Timer t(7);
    FakeFlash flash(32);
    laps::Store store;
    CHECK(store.begin(flash, 40));
    while (store.wantsErase(4)) CHECK(store.eraseOne());
    t.laps = &store;
    t.seats[2] = {true, 5806, 900};
    World w;
    w.timers = {&t};
    w.lossPct = loss;
    Set& a = w.add();
    CHECK(w.pair(a, t) && w.linked(a, t, 30000));
    struct : course::Board::Keep {
        const char* save(const char*) override { return nullptr; }
    } keep;
    std::unique_ptr<course::Board> board;
    constexpr uint32_t kMine = 0x11, kOther = 0x22;
    uint16_t id = 0;
    std::vector<uint32_t> between;
    uint32_t starts = 0;
    const auto run = [&](uint32_t ms) {
        for (const uint32_t end = w.now + ms; w.now < end; w.run(10)) {
            board->follow(*a.link, kMine, 4000, 60000, w.now);
            course::Splits& sp = board->splits();
            if (sp.starts() == starts) continue;   // else the other timer's are wanted from the first
            starts = sp.starts();
            for (size_t i = 0; i < between.size(); ++i) {
                course::Pass p;
                p.timer = kOther, p.id = (uint32_t)i + 1, p.ms = between[i], p.mhz = 5806, p.seat = 2;
                sp.passed(p);
            }
        }
    };
    const auto begin = [&] {
        board.reset(new course::Board(keep));
        char out[200];
        size_t len;
        CHECK(board->api("POST", "/api/course", "n=2&id0=00000011&id1=00000022", out, sizeof out, &len) == 200);
        starts = 0;
        run(200);
    };
    const auto pass = [&](bool saved = true) {
        t.station->addPass(2, w.now, 900);
        ++id;
        if (saved) CHECK(store.write(laps::passRecord(t.boot, id, 2, w.now, 900, t.seats[2].mhz)) == laps::Store::Wrote::Yes);
    };
    // The channels of all passes held, and each lap that is over: why its
    // first leg has no time, or "ok".
    const auto channels = [&] {
        std::string s;
        for (uint32_t n = 1; n <= a.link->passCount(); ++n) if (a.link->pass(n)->seat == 2) s += std::to_string(a.link->pass(n)->mhz) + " ";
        return s;
    };
    const auto legs = [&] {
        std::map<uint32_t, course::Why> by;
        course::Splits& sp = board->splits();
        sp.work();
        for (const course::Lap* l = sp.after(0); l; l = sp.after(l->n))
            if (!l->gone && !l->open) by[l->startMs] = sp.leg(*l, 0).why;
        std::string s;
        for (auto& [ms, why] : by) s += why == course::Why::Ok ? "ok " : why == course::Why::Unknown ? "unknown " : "other ";
        return s;
    };
    const auto until = [&](auto f, const char* want, uint32_t ms) {
        for (const uint32_t end = w.now + ms; w.now < end; run(100))
            if (f() == want) return true;
        return printf("  %s, not %s\n", f().c_str(), want), false;
    };
    begin();
    run(5000);
    for (int i = 0; i < 3; ++i) {
        pass();
        run(5000);
        if (i < 2) between.push_back(w.now);
        run(10000);
    }
    CHECK(until(channels, "5806 5806 5806 ", 100));
    t.seats[2].mhz = 5658;
    run(10000);
    pass();
    run(8000);
    pass(false);   // its flash did not take this one
    CHECK(until(channels, "5806 5806 5806 5658 5658 ", loss ? 10000 : 2000));
    // Told again they are as they were: another course and back.
    begin();
    CHECK(until(legs, "ok ok other ", 1000));
    const uint32_t found = a.link->channelsFound();
    a.start(w.now);
    begin();
    CHECK(until(channels, "0 0 0 0 0 ", 60000) && a.link->channelsFound() == found);
    run(200);
    CHECK(until(legs, "unknown unknown unknown unknown ", 1000));
    CHECK(until(channels, "5806 5806 5806 5658 0 ", 120000) && a.link->channelsFound() == found + 1);
    CHECK(until(legs, "ok ok unknown ", 1000));
    // One flown now is known at once.
    pass();
    CHECK(until(channels, "5806 5806 5806 5658 0 5658 ", loss ? 10000 : 3000));
    // Another channel at the timer itself, while it is out of range or just as
    // somebody passes. What was flown then is told before the change is seen.
    std::string all = "5806 5806 5806 5658 0 5658 ";
    uint16_t mhz = 5658;
    for (const uint32_t away : {0u, 10000u, 40000u, 120000u}) {
        run(10000);
        pass();
        run(90000);
        all += std::to_string(mhz) + " ";
        CHECK(until(channels, all.c_str(), 1000));
        const uint32_t before = w.now - 20000;
        t.deafUntil = w.now + away;
        t.seats[2].mhz = mhz = (uint16_t)(mhz + 20);
        pass();
        run(8000);
        pass();
        // Another seat's, held back until now.
        t.station->addPass(0, before, 900);
        ++id;
        run(away + (loss ? 30000 : 8000));
        const std::string now = channels();
        CHECK(now.find(std::to_string(mhz - 20) + " ", all.size()) == std::string::npos);
        all += std::to_string(mhz) + " " + std::to_string(mhz) + " ";
        CHECK(until(channels, all.c_str(), 200000));
    }
    // Started in a round: not known until that is over.
    a.start(w.now);
    t.inRound = true;
    run(20000);
    pass();
    run(100000);
    CHECK(channels().find("5806") == std::string::npos);
    t.inRound = false;
    CHECK(until(channels, (all + std::to_string(mhz) + " ").c_str(), 300000));
}

// What the base station could not store, it does not say that it has, and asks
// for it again. Nor what the timer took and lost.
static void savedFails() {
    Timer t(7);
    FakeFlash flash(32), modesFlash(14);
    laps::Store store, modes;
    CHECK(store.begin(flash, 40) && modes.begin(modesFlash, 41));
    while (store.wantsErase(4)) CHECK(store.eraseOne());
    while (modes.wantsErase(2)) CHECK(modes.eraseOne());
    uint16_t n = 0;
    auto fly = [&](unsigned count) {
        for (; count--;) {
            ++n;
            CHECK(store.write(laps::passRecord(t.boot, n, 2, n * 1000u, 900, 5806)) == laps::Store::Wrote::Yes);
        }
    };
    fly(100);
    t.laps = &store;
    World w;
    w.timers = {&t};
    Set& a = w.add();
    const auto get = [&] { return w.api(a, "GET", "", 200, "/api/laps"); };
    const auto until = [&](unsigned laps, uint32_t ms) {
        char text[60];
        snprintf(text, sizeof text, "\"laps\":%u,\"all\":true,\"clearing\":false,", laps);
        for (const uint32_t end = w.now + ms; w.now < end; w.run(100))
            if (has(get(), text)) return true;
        return printf("  not %u: %s\n", laps, get().c_str()), false;
    };
    CHECK(w.pair(a, t) && w.linked(a, t, 30000) && until(100, 300000));
    // So many writes to the base station's flash do not take.
    for (unsigned refuse = 1; refuse <= 6; ++refuse) {
        a.flash.refuse = refuse;
        fly(1);
        bool lie = false;
        for (const uint32_t end = w.now + 120000; w.now < end; w.run(100)) {
            const std::string is = get();
            char here[24];
            snprintf(here, sizeof here, "\"laps\":%u,", n);
            // The status with the new one comes a little after it was flown.
            lie |= end - w.now < 110000 && has(is, "\"all\":true") && !has(is, here);
        }
        CHECK(!lie && until(n, 60000));
    }
    // As many more as bring the byte that says so round to the same: while
    // the timer is away, and in a round that is told all the while.
    for (bool away : {true, false}) {
        while (store.wantsErase(4)) CHECK(store.eraseOne());
        const uint8_t was = (uint8_t)store.newest();
        if (away) t.deafUntil = w.now + 60000;
        else t.inRound = true;
        w.run(10000);
        fly(200), w.run(5000), fly(55);
        CHECK((uint8_t)store.newest() == was);
        w.run(60000);
        t.inRound = false;
        CHECK(until(n, 300000));
    }
    // The timer takes the clear, and starts again before that is on its flash.
    t.modes = &modes;
    for (unsigned times : {1u, 2u}) {
        fly(5);
        w.run(130000);
        char text[60];
        snprintf(text, sizeof text, "clear=%lu&area=%u&timer=%s", (unsigned long)store.newest(), store.area(), idText(t.id).c_str());
        t.loseClear = true;
        w.api(a, "POST", text, 200, "/api/laps");
        for (unsigned k = 0; k < times; ++k) {
            w.run(2500);
            t.start(w.now);
        }
        CHECK(has(get(), "\"clearing\":true"));
        t.loseClear = false;
        for (const uint32_t end = w.now + 120000; w.now < end && !store.clearing();) w.run(100);
        CHECK(store.clearing());
        while (store.clearing()) CHECK(store.wipeSome());
        const int asked = t.modesAsked;
        CHECK(until(0, 120000));
        w.run(180000);
        CHECK(t.modesAsked > asked && store.passes() == 0 && has(get(), "\"clearing\":false"));
    }
}

// A timer that does not know what day it is gets it once in each start, for
// the date of its laps; and whose laps begin anew is read from the newest.
static void savedDates(unsigned loss) {
    Timer t(7);
    FakeFlash flash(32), other(32);
    laps::Store store, anew;
    CHECK(store.begin(flash, 40) && anew.begin(other, 41));
    const auto fly = [&](laps::Store& s, unsigned count) {
        while (s.wantsErase(4)) CHECK(s.eraseOne());
        for (unsigned n = 1; n <= count; ++n) CHECK(s.write(laps::passRecord(t.boot, (uint16_t)n, 2, n * 1000u, 900, 5806)) == laps::Store::Wrote::Yes);
    };
    fly(store, 400);
    World w;
    w.timers = {&t};
    w.lossPct = loss;
    Set& a = w.add();
    CHECK(w.pair(a, t) && w.linked(a, t, 30000));
    const int64_t atZero = 1798012000000;   // UTC when w.now is 0
    const auto page = [&](int64_t offMs) {
        unsigned long run;
        long long now;
        const std::string s = w.api(a, "GET", "", 200, "/api/time");
        CHECK(sscanf(s.c_str(), "{\"run\":%lu,\"now\":%lld,", &run, &now) == 2);
        char f[160];
        snprintf(f, sizeof f, "run=%lu&now=%lld&utc=%lld&rtt=20&tz=60&force=1", run, now, (long long)(atZero + w.now + offMs));
        w.api(a, "POST", f, 200, "/api/time");
    };
    const auto off = [&] { return laps::utcOf(t.date) - t.date.ms - atZero; };   // how wrong it was told
    page(0);
    w.run(60000);
    CHECK(!t.told);   // a timer that saves none has no use for it
    t.laps = &store;
    w.run(60000);
    CHECK(t.told == 1 && t.date.more == (uint8_t)walltime::From::Page && off() > -1000 && off() < 1000);
    page(500);
    w.run(300000);
    CHECK(t.told == 1);
    page(60000);
    w.run(60000);
    CHECK(t.told == 2 && off() > 59000 && off() < 61000);
    t.start(w.now);
    w.run(120000);
    CHECK(t.told == 3 && off() > 59000 && off() < 61000);
    // Its GPS tells it: nothing to say, in the next start either once it does.
    t.utcMs = (uint64_t)(atZero + w.now);
    t.start(w.now);
    w.run(20000);
    const int told = t.told;
    w.run(300000);
    CHECK(t.told == told);
    t.utcMs = 0;
    // Its laps begin anew while they are read down: the places so far say
    // nothing of the new ones.
    a.copy = base::LapCopy();
    FakeFlash clean(8);
    CHECK(a.copy.begin(clean, 5));
    t.start(w.now);
    for (const uint32_t end = w.now + 300000; w.now < end && a.copy.laps(41) < 20;) w.run(100);
    CHECK(a.copy.laps(41) >= 20 && !a.copy.whole(41));
    fly(anew, 30);
    t.laps = &anew;
    const auto all = [&] {
        for (const uint32_t end = w.now + 600000; w.now < end; w.run(100))
            if (has(w.api(a, "GET", "", 200, "/api/laps"), "\"all\":true")) return true;
        return false;
    };
    CHECK(all() && a.copy.laps(42) == 30 && a.copy.whole(42));
    fly(anew, 300);
    for (const uint32_t end = w.now + 120000; w.now < end && has(w.api(a, "GET", "", 200, "/api/laps"), "\"all\":true");) w.run(100);   // it says so
    CHECK(all() && a.copy.laps(42) == 330);
    CHECK(has(w.api(a, "GET", "before=0", 200, "/api/laps"), "\"peak\":900,\"mhz\":5806}"));
    // A guest does not date its owner's laps.
    Set& b = w.add();
    const int before = t.told;
    CHECK(w.lend(t, b, a));
    b.link->wall().gps(w.now, atZero + w.now, 1);
    w.run(120000);
    laps::Record date;
    uint8_t args[gate::kTimeArgs];
    CHECK(laps::dateRecord(t.boot, w.now, atZero, 1, &date));
    gate::timeArgs(date, args);
    CHECK(b.link->command(gate::kCmdTime, args, sizeof args, w.now, true));
    w.run(8000);
    CHECK(t.told == before && b.link->failed(gate::kCmdTime));
}

// The timer's power modes: copied and told, a change soon, and there without it.
static void savedModes(unsigned loss) {
    using modes::Mode;
    using modes::Why;
    Timer t(7);
    FakeFlash flash(14);
    laps::Store store;
    CHECK(store.begin(flash, 40));
    while (store.wantsErase(2)) CHECK(store.eraseOne());
    World w;
    w.timers = {&t};
    w.lossPct = loss;
    const auto write = [&](laps::Kind kind, Mode mode, Why why, uint16_t boot, uint32_t ms) {
        modes::Now n;
        n.mode = mode, n.why = why, n.seat = 3;
        n.battery.mv = 3600, n.battery.pct = 15;
        CHECK(store.write(modes::record(kind, boot, ms, n)) == laps::Store::Wrote::Yes);
    };
    const uint16_t before = (uint16_t)(t.boot - 1);
    laps::Record date;
    write(laps::Kind::Mode, Mode::Awake, Why::Start, before, 0);
    CHECK(laps::dateRecord(before, 1000, 1798000000000, 3, &date) && store.write(date) == laps::Store::Wrote::Yes);
    for (unsigned i = 1; i <= 60; ++i) write(laps::Kind::Battery, Mode::Awake, Why::None, before, i * 600000);
    write(laps::Kind::Mode, Mode::Off, Why::Asked, before, 36300000);
    write(laps::Kind::Mode, Mode::Awake, Why::Start, t.boot, 0);
    Set& a = w.add();
    const auto get = [&](Set& s, const char* form, int want = 200) { return w.api(s, "GET", form, want, "/api/modes"); };
    const auto until = [&](Set& s, const char* form, const char* text, uint32_t ms) {
        for (const uint32_t end = w.now + ms; w.now < end; w.run(100))
            if (has(get(s, form), text)) return true;
        return printf("  not \"%s\": %.600s\n", text, get(s, form).c_str()), false;
    };
    CHECK(w.pair(a, t) && w.linked(a, t, 30000));
    // An older timer has none: said so, and nothing is asked.
    w.run(120000);
    CHECK(get(a, "") == "{\"timer_id\":\"00000007\",\"log\":{\"works\":true,\"all\":false,\"newest\":0}}" && !t.modesAsked);
    CHECK(get(a, "before=0") == "{\"timer_id\":\"00000007\",\"log\":{\"works\":true,\"all\":false,\"newest\":0},\"items\":[],\"more\":false}");
    t.modes = &store;
    CHECK(until(a, "", "\"all\":true", 300000));
    char text[200];
    snprintf(text, sizeof text, "\"items\":[{\"at\":%lu,\"boot\":%u,\"ms\":0,\"utc\":null,\"from\":null,\"mode\":\"awake\",\"why\":\"start\",\"for_ms\":null,\"mv\":3600,",
             (unsigned long)store.newest(), t.boot);
    std::string s = get(a, "before=0");
    CHECK(has(s, text) && has(s, "\"last\":true,\"seen_ms\":") && !has(s, "\"seen_ms\":null") && has(s, "\"more\":true") && !has(s, "gap"));
    // The start before has its date, but how long it was off takes both.
    CHECK(has(s, "\"ms\":36300000,\"utc\":1798036299000,\"from\":\"gps\",\"mode\":\"off\",\"why\":\"asked\",\"for_ms\":null,"));
    CHECK(laps::dateRecord(t.boot, 60000, 1798043560000, 1, &date) && store.write(date) == laps::Store::Wrote::Yes);
    CHECK(until(a, "before=0", "\"utc\":1798036299000,\"from\":\"gps\",\"mode\":\"off\",\"why\":\"asked\",\"for_ms\":7201000,", 150000));
    // As the timer itself would say it, to the end.
    struct Mine : modejson::Log {
        laps::Store& store;
        explicit Mine(laps::Store& s) : store(s) {}
        int read(laps::Place at, laps::Placed* out, unsigned n) override {
            int k = 0;
            while (k < (int)n && store.before(&at, &out[k].r) > 0) out[k++].at = at;
            return k;
        }
        bool all(void (*f)(void*, laps::Place, const laps::Record&), void* me) override { return store.all(f, me); }
    } mine(store);
    struct Text : modejson::Out {
        std::string s;
        void add(const char* x) override { s += x; }
    };
    laps::Place at = store.newest();
    unsigned answers = 0;
    for (bool more = true; more && answers < 5; ++answers) {
        snprintf(text, sizeof text, "before=%lu", (unsigned long)at);
        s = get(a, text);
        Text own;
        CHECK(modejson::answer(&mine, modejson::Head(), (long)at, own));
        CHECK(s.substr(s.find("\"items\"")) == own.s.substr(own.s.find("\"items\"")));
        more = has(s, "\"more\":true");
        at = (laps::Place)atol(s.c_str() + s.rfind("{\"at\":") + 6);
    }
    CHECK(answers == 2);
    // A change shows in the status, and is asked for at once.
    const uint32_t from = w.now;
    write(laps::Kind::Mode, Mode::Rest, Why::Idle, t.boot, w.now);
    t.resting = true;
    CHECK(until(a, "before=0", "\"mode\":\"rest\",\"why\":\"idle\"", 90000));
    if (!loss) printf("  power modes: a change is at the base station after %u ms\n", w.now - from);
    CHECK(loss || w.now - from < 20000);
    // Never in a round (modesPage() checks), nor much more often than it is told:
    // 11 times, and again for each answer that is lost.
    const int asked = t.modesAsked;
    t.inRound = true;
    w.run(300000);
    CHECK(t.modesAsked - asked <= 1);   // on its way already
    t.inRound = false;
    w.run(600000);
    CHECK(t.modesAsked - asked >= 4 && t.modesAsked - asked <= (loss ? 24 : 14));
    // The base station starts again without the timer: it is all here, but not
    // how long the last one went on.
    a.start(w.now);
    s = get(a, "before=0");
    CHECK(has(s, "\"all\":false") && has(s, "\"mode\":\"rest\"") && has(s, "\"last\":true,\"seen_ms\":null"));
    CHECK(until(a, "", "\"all\":true", 120000));
    // The timer starts anew: the end of the one before is not known.
    write(laps::Kind::Mode, Mode::Unknown, Why::Restart, t.boot, w.now);
    t.start(w.now);
    t.resting = false;
    write(laps::Kind::Mode, Mode::Awake, Why::Start, t.boot, 0);
    CHECK(until(a, "before=0", "\"mode\":\"unknown\",\"why\":\"restart\",\"for_ms\":null", 90000));
    // A guest gets none of them.
    Set& b = w.add();
    CHECK(w.lend(t, b, a));
    const int before2 = t.modesAsked;
    w.run(120000);
    const uint8_t args[4] = {};
    CHECK(b.link->command(gate::kCmdGetModes, args, sizeof args, w.now, true));
    w.run(8000);
    CHECK(get(b, "before=0") == "{\"timer_id\":\"00000007\",\"log\":{\"works\":true,\"all\":false,\"newest\":0},\"items\":[],\"more\":false}" && t.modesAsked == before2);
    CHECK(has(get(a, "before=0"), "\"why\":\"restart\""));
}

// A timer out of reach, one whose round does not stop, and Cancel.
static void stoppingFails() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set& a = w.add();
    CHECK(w.pair(a, t) && w.linked(a, t, 20000));
    Set& b = w.add();
    CHECK(w.lend(t, b, a));
    t.inRound = t.stuck = true;
    a.sim = false;
    CHECK(w.until(a, "\"guest\":{", 120000));
    w.post(a, "do=stop");
    CHECK(w.until(a, "\"step_id\":\"00000007\",\"step\":\"failed\",\"why\":\"the timer could not end the friend's round\"", 62000) && t.keeper->guest());
    w.run(1000);
    t.stuck = false;
    w.post(a, "do=stop");
    w.post(a, "do=find", 400);
    w.post(a, "do=cancel");
    CHECK(has(w.get(a), "\"step\":\"idle\"") && a.link->taking() == base::Link::Take::No);
    w.run(30000);
    CHECK(t.keeper->guest() && t.inRound);
    w.timers.clear();
    w.run(61000);
    w.post(a, "do=stop");
    CHECK(w.until(a, "\"step_id\":\"00000007\",\"step\":\"failed\",\"why\":\"the timer does not answer", 62000));
    CHECK(has(w.get(a), "\"guest\":{\"by\""));   // as it last said
    w.timers = {&t};
    w.run(5000);
    CHECK(t.keeper->guest() && t.inRound);   // and it is not stopped later
    w.post(a, "do=stop");
    CHECK(w.linked(a, t, 60000) && !t.inRound && !t.keeper->guest());
}

// What is saved here is told as the timer's it is, and as nobody's until that
// is known: not the other's, which is all there is.
static void savedWhose() {
    Timer t(7), u(8);
    FakeFlash flash[4] = {FakeFlash(32), FakeFlash(32), FakeFlash(14), FakeFlash(14)};
    laps::Store store[4];
    for (int i = 0; i < 4; ++i) {
        CHECK(store[i].begin(flash[i], 10 * i + 10));
        while (store[i].wantsErase(2)) CHECK(store[i].eraseOne());
    }
    for (uint16_t n = 1; n <= 60; ++n) CHECK(store[0].write(laps::passRecord(t.boot, n, 2, n * 1000u, 900, 5806)) == laps::Store::Wrote::Yes);
    for (uint16_t n = 1; n <= 10; ++n) CHECK(store[1].write(laps::passRecord(u.boot, n, 2, n * 1000u, 900, 5806)) == laps::Store::Wrote::Yes);
    modes::Now awake;
    awake.mode = modes::Mode::Awake, awake.why = modes::Why::Start, awake.battery.mv = 3600;
    CHECK(store[2].write(modes::record(laps::Kind::Mode, t.boot, 0, awake)) == laps::Store::Wrote::Yes);
    awake.battery.mv = 4100;
    CHECK(store[3].write(modes::record(laps::Kind::Mode, u.boot, 0, awake)) == laps::Store::Wrote::Yes);
    World w;
    w.timers = {&t, &u};
    Set& a = w.add();
    const auto laps = [&](int want = 200) { return w.api(a, "GET", "before=0", want, "/api/laps"); };
    const auto modes = [&](int want = 200) { return w.api(a, "GET", "before=0", want, "/api/modes"); };
    const auto until = [&](const auto& get, const char* text) {
        for (const uint32_t end = w.now + 400000; w.now < end; w.run(100))
            if (has(get(), text)) return true;
        return printf("  not \"%s\": %s\n", text, get().c_str()), false;
    };
    CHECK(w.pair(a, t) && w.linked(a, t, 30000));
    t.laps = &store[0], t.modes = &store[2];
    CHECK(until(laps, "{\"timer_id\":\"00000007\",\"saved\":{\"works\":true,\"laps\":60,\"all\":true,\"clearing\":false,\"area\":11,"));
    CHECK(until(modes, "\"all\":true") && has(modes(), "{\"timer_id\":\"00000007\",\"log\":{\"works\":true,") && has(modes(), "\"mv\":3600,"));
    CHECK(w.pairUse(a, u) && w.linked(a, u, 30000));
    const char* none = "{\"timer_id\":\"00000008\",\"saved\":{\"works\":true,\"laps\":0,\"all\":false,\"clearing\":false,\"area\":0,\"newest\":0},\"laps\":[],\"more\":false}";
    const char* noModes = "{\"timer_id\":\"00000008\",\"log\":{\"works\":true,\"all\":false,\"newest\":0},\"items\":[],\"more\":false}";
    w.run(120000);
    CHECK(laps() == none && modes() == noModes);   // it has none that it tells of
    u.laps = &store[1], u.modes = &store[3];
    CHECK(until(laps, "\"laps\":10,\"all\":true,\"clearing\":false,\"area\":21,") && until(modes, "\"all\":true") && has(modes(), "\"mv\":4100,") && !has(modes(), "\"mv\":3600,"));
    // The base station starts again, and no timer is near.
    w.timers.clear();
    a.start(w.now);
    w.run(20000);
    CHECK(has(laps(), "{\"timer_id\":\"00000008\",\"saved\":{\"works\":true,\"laps\":10,\"all\":false,\"clearing\":false,\"area\":21,") && has(laps(), "\"n\":10,"));
    CHECK(has(modes(), "\"mv\":4100,") && has(modes(), "\"all\":false"));
    w.post(a, "do=use&id=00000007");
    CHECK(has(laps(), "{\"timer_id\":\"00000007\",\"saved\":{\"works\":true,\"laps\":60,\"all\":false,\"clearing\":false,\"area\":11,") && has(laps(), "\"n\":60,"));
    CHECK(has(modes(), "{\"timer_id\":\"00000007\",") && has(modes(), "\"mv\":3600,") && !has(modes(), "\"mv\":4100,"));
    // Not read is not "none".
    a.flash.readFails = a.modesFlash.readFails = true;
    CHECK(has(laps(500), "could not be read") && has(modes(500), "could not be read"));
    a.flash.readFails = a.modesFlash.readFails = false;
    CHECK(has(laps(), "\"n\":60,") && has(modes(), "\"mv\":3600,"));
}

// Several timers on one base station: one is in use, and what the page has is
// that one's at once, also when they are at the same start.
static void several() {
    Timer t(7), u(8);
    World w;
    w.timers = {&t, &u};
    Set& s = w.add();
    CHECK(w.pair(s, t) && w.linked(s, t, 20000) && w.carries(s, t, 40));
    t.boot = u.boot = 500;
    t.seats[2].on = u.seats[2].on = true, t.seats[2].mhz = 5658, u.seats[2].mhz = 5880;
    t.start(w.now), u.start(w.now);
    CHECK(w.linked(s, t, 30000));
    w.run(62000);
    CHECK(w.pairUse(s, u) && w.linked(s, u, 20000) && s.store.use == 1 && t.store.record != u.store.record);
    CHECK(has(w.get(s), "\"id\":\"00000008\"") && has(w.get(s), "{\"id\":\"00000007\",\"name\":\"\",\"use\":false") && has(w.get(s), "{\"id\":\"00000008\",\"name\":\"\",\"use\":true"));
    CHECK(w.carries(s, u, 41) && !t.done.count(41));
    CHECK(s.link->otaKnown());
    char out[8192];
    size_t len;
    const auto state = [&] { return s.link->api("GET", "/api/state", "", w.now, out, sizeof out, &len), std::string(out, len); };
    for (int i = 0; i < 6; ++i) {
        Timer& next = i % 2 ? u : t;
        w.run(20000);
        CHECK(has(state(), i % 2 ? "\"mhz\":5658" : "\"mhz\":5880"));
        w.post(s, i % 2 ? "do=use&id=00000008" : "do=use&id=00000007");
        CHECK(has(state(), i % 2 ? "\"mhz\":5880" : "\"mhz\":5658") && !has(state(), i % 2 ? "\"mhz\":5658" : "\"mhz\":5880") && s.link->linkUp(w.now));
        CHECK(w.linked(s, next, 10000) && w.carries(s, next, (uint8_t)(50 + i)) && s.link->otaKnown());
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
    CHECK(w.pairUse(s, u) && w.linked(s, u, 20000) && s.store.use == 3);
    // Its own, forgotten by the timer: paired anew once it is forgotten here too.
    t.keeper->remove();
    w.post(s, "do=use&id=00000007");
    w.run(62000);
    w.post(s, "do=find");
    CHECK(w.until(s, "\"id\":\"00000007\",\"rssi\":-60,\"state\":\"free\"", pairing::kFindMs));
    const Bytes was = s.store.pair;
    CHECK(has(w.api(s, "POST", "do=blink&id=00000007", 400), "forget it here first") && s.store.pair == was);
    w.post(s, "do=forget&alone=1&id=00000007");
    CHECK(w.pair(s, t) && w.linked(s, t, 20000) && s.store.use == 0 && same(s.store.pair, t.store.record));
}

// The pair is stored, and what was to be written after it is not: after a
// restart the timer is there all the same, and the next one can be added.
static void halfStored() {
    Timer t(7), u(8);
    World w;
    w.timers = {&t, &u};
    Set& s = w.add();
    CHECK(w.pair(s, t) && w.linked(s, t, 20000));
    s.store.pending = s.store.pair;
    s.start(w.now);
    CHECK(s.store.pending.empty() && w.linked(s, t, 20000));
    // With another key it is another pair: that one waits still.
    const Bytes other = stored(7, 3);
    CHECK(other != s.store.pair);
    s.store.pending = other;
    s.start(w.now);
    CHECK(s.store.pending == other && same(s.store.pair, t.store.record));
    w.post(s, "do=cancel&alone=1");
    // Which one is in use could not be stored: told.
    w.timers = {&u};
    w.run(120000);
    s.store.noUse = true;
    w.pair(s, u);
    CHECK(has(w.get(s), "could not store that it is the one in use") && s.pairs->inUse() == u.id);
    s.store.noUse = false;
}

// One that is paired takes the count of the laps from none that works: it is
// followed beside that one.
static void addedBeside() {
    for (int i = 0; i < 24; ++i) {
        Timer t(7), u(8);
        World w;
        w.timers = {&t, &u};
        w.lossPct = i % 2 * 10;
        Set& s = w.add();
        const auto uses = [&](int place) {
            return s.store.use == place && has(w.get(s), place ? "\"state\":\"paired\",\"id\":\"00000008\"" : "\"state\":\"paired\",\"id\":\"00000007\"") && has(w.get(s), "\"aside\":null,");
        };
        const auto beside = [&](Timer& other) {
            for (const uint32_t end = w.now + 40000; w.now < end; w.step())
                if (const base::Link* l = s.crew->of(other.id); l && l != s.link.get() && l->boot() == other.boot && l->linkUp(w.now)) return true;
            return false;
        };
        w.post(s, "do=owner&name=Anna");
        // The first.
        CHECK(w.pair(s, t) && uses(0) && w.linked(s, t, 30000));
        w.run(5000);
        const bool gone = i % 3 == 1, goes = i % 3 == 2;
        if (gone) {
            w.timers = {&u};
            w.run(120000);
            CHECK(!s.link->linkUp(w.now));
        }
        w.post(s, "do=find");
        if (goes) w.timers = {&u};   // that was not known when it began
        CHECK(w.pair(s, u) && s.store.pending.empty() && uses(gone));
        w.timers = {&t, &u};
        CHECK(w.linked(s, gone ? u : t, 60000) && beside(gone ? t : u));
        // What the other one has to know, and what is to be known of it.
        w.run(30000);
        CHECK(!strcmp(u.keeper->owner(), "Anna"));
        if (gone) continue;
        // Either is told to forget, and paired again.
        for (Timer* again : {&u, &t}) {
            const int place = again == &u;
            CHECK(uses(0));
            char form[40];
            snprintf(form, sizeof form, "do=forget&id=%08lX", (unsigned long)again->id);
            for (int n = 0; n < 6 && !again->store.record.empty(); ++n) {
                w.post(s, form);
                for (const uint32_t end = w.now + 25000; w.now < end && has(w.get(s), "\"step\":\"forgetting\"");) w.run(100);
            }
            CHECK(again->store.record.empty() && s.store.places[place].empty() && uses(place ? 0 : 1));
            CHECK(w.linked(s, place ? t : u, 60000));
            w.run(62000);
            CHECK(w.pair(s, *again) && same(s.store.places[place], again->store.record) && uses(place ? 0 : 1) && beside(*again));
        }
        // The base station starts again before it has taken note that it is done.
        s.store.pending = s.store.places[0];
        s.start(w.now);
        CHECK(uses(1) && s.store.pending.empty() && same(s.store.pair, t.store.record) && w.linked(s, u, 60000) && beside(t));
    }
}

// What this end calls a timer: still said after a start with the timer off.
static void named() {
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
    CHECK(has(w.get(s), "\"name\":\"Back field\""));
    w.timers.clear();
    s.start(w.now);
    CHECK(has(w.get(s), "\"name\":\"Back field\""));
    // Paired anew: nothing of the pair before.
    w.timers = {&t};
    t.store.erase();
    t.start(w.now);
    w.post(s, "do=forget&alone=1");
    w.run(62000);
    CHECK(w.pair(s, t) && w.linked(s, t, 20000) && has(w.get(s), "\"name\":\"\""));
}

// A friend's timer is done with, and a friend's round stopped, in the list
// while another is in use.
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
    CHECK(w.lend(t, b, a) && b.store.use == 0 && t.khz == u.khz);   // its own answers: one radio for both
    w.post(b, "do=name&id=00000007&name=Kim's");
    CHECK(has(w.get(b), "\"name\":\"Kim's\"") && b.store.places[1].empty());
    w.post(b, "do=use&id=00000008");
    CHECK(w.linked(b, u, 30000));
    // Done with it: the one in use is so again, also stored all the time.
    w.post(b, "do=forget&id=00000007");
    CHECK(has(w.get(b), "\"step\":\"forgetting\"") && b.store.use == 0);
    // The link is that one's meanwhile: a start would be too.
    for (const char* path : {"/api/cmd", "/api/ota"}) CHECK(has(w.api(b, "POST", "cmd=start&delay=2000", 400, path), "a timer is being forgotten"));
    CHECK(!b.link->waits(gate::kCmdRaceStart));
    w.post(b, "do=find", 400);
    for (uint32_t end = w.now + 25000; w.now < end && has(w.get(b), "\"step\":\"forgetting\"");) w.run(100);
    CHECK(has(w.get(b), "\"state\":\"paired\",\"id\":\"00000008\"") && b.store.use == 0);
    CHECK(!has(w.get(b), kListed) && has(w.get(b), "\"step\":\"idle\"") && w.linked(b, u, 30000));
    w.run(pairing::kLeaveMs + 1000);
    CHECK(!t.keeper->guest() || loss);
    w.takes(a);
    CHECK(w.linked(a, t, 60000));
    // Cancel ends the wait, as it was. Out of reach it asks nobody.
    CHECK(w.lend(t, b, a));
    w.post(b, "do=use&id=00000008");
    CHECK(w.linked(b, u, 30000));
    w.timers = {&u};
    w.run(9000);
    if (!loss) {
        w.post(b, "do=forget&id=00000007");
        CHECK(has(w.get(b), "\"step\":\"forgetting\""));
        w.post(b, "do=cancel");
        CHECK(has(w.get(b), "\"step\":\"idle\"") && has(w.get(b), "\"id\":\"00000008\",\"khz\"") && has(w.get(b), kListed));
    }
    w.run(20000);
    CHECK(has(w.get(b), kListed) && w.linked(b, u, 30000));
    w.post(b, "do=forget&id=00000007");
    CHECK(!has(w.get(b), kListed) && has(w.get(b), "\"step\":\"idle\"") && b.link->linkUp(w.now) + loss);
    // Its owner uses another, and stops the round here: it is then the one in use.
    Timer v(9);
    w.timers = {&t, &u, &v};
    w.run(62000);
    CHECK(w.visit(b, t));
    CHECK(has(w.api(b, "POST", "do=stop&id=00000007", 400), "only its owner"));
    t.inRound = true;
    a.sim = false;
    CHECK(w.pairUse(a, v) && w.linked(a, v, 30000) && a.store.use == 1);
    CHECK(has(w.api(a, "POST", "do=stop&id=00000008", 400), "not paired"));
    a.store.full = true;
    CHECK(has(w.api(a, "POST", "do=stop&id=00000007", 400), "could not store") && has(w.get(a), "\"id\":\"00000009\",\"khz\"") && a.link->taking() == base::Link::Take::No);
    a.store.full = false;
    w.post(a, "do=stop&id=00000007");
    CHECK(a.store.use == 0 && w.linked(a, t, 60000) && !t.keeper->guest() && !t.inRound);
}

// The timer knows whose it is, and the base station goes by that.
static void roles() {
    Timer t(7);
    World w;
    w.timers = {&t};
    Set &a = w.add(), &b = w.add();
    CHECK(w.pair(a, t) && w.linked(a, t, 20000) && w.lend(t, b, a));
    // Wrong here: held as its own.
    base::Pairs::Timer held;
    CHECK(b.pairs->timer(0, &held));
    pairing::Record r;
    r.pair = *held.pair, r.id = held.id, r.channel = held.channel;
    uint8_t raw[pairing::kRecordBytes];
    pairing::write(r, raw);
    Bytes own(raw, raw + sizeof raw);
    own.resize(base::Pairs::kStored);
    b.store.places[0] = own;
    b.start(w.now);
    CHECK(has(w.get(b), "\"mine\":true") && w.linked(b, t, 20000) && w.until(b, "\"mine\":false", 1000) && b.store.places[0].empty());
    // Its owner is removed on its page just as a friend asks for it: nobody's, and not that friend's without the colours.
    a.sim = false;
    CHECK(w.shows(a, "\"guest\":{\"by\":", 60000));   // the button is there then
    w.post(a, "do=take");
    CHECK(w.until(b, "\"timers\":[]", 60000) && w.linked(a, t, 60000));
    w.leaves(a);
    w.run(62000);
    w.post(b, "do=find");
    CHECK(w.until(b, "\"state\":\"alone\"", pairing::kFindMs));
    CHECK(t.keeper->remove() && t.keeper->is() == pairing::Keeper::Is::Unowned);
    w.post(b, "do=guest&id=00000007");
    CHECK(w.until(b, "\"step\":\"failed\"", 40000) && has(w.get(b), "\"timers\":[]") && t.keeper->is() == pairing::Keeper::Is::Unowned);
}

static void load(const char* name, uint8_t* out, size_t n) {
    FILE* f = fopen((std::string("../firmware/test/fixtures/ota/") + name).c_str(), "rb");
    if (!f || fread(out, 1, n, f) != n) printf("missing fixture %s\n", name), exit(1);
    fclose(f);
}

// Several timers followed at once (crew.h).
struct Course {
    World w;
    std::vector<std::unique_ptr<Timer>> timers;
    Set* s;
    struct Made {
        std::map<uint32_t, uint32_t> passes;   // not here yet: by their time
        uint32_t run = 0, read = 0;   // the link may be another one: the numbers go on with the run
    };
    std::vector<Made> made;
    std::vector<uint32_t> waits;
    unsigned twice = 0;
    // channels: each one's.
    explicit Course(std::vector<uint8_t> channels, unsigned loss = 0, float snr = 9) {
        s = &w.add();
        for (size_t i = 0; i < channels.size(); ++i) {
            timers.emplace_back(new Timer((uint32_t)(11 + i)));
            Timer& t = *timers.back();
            // Two of 65,536 nets are seldom the same, but the base station could not follow both.
            Bytes b;
            const auto net = [](const Bytes& of) { return of[6] | of[7] << 8; };
            for (bool again = true; again;) {
                b = stored(t.id, channels[i]);
                again = !net(b);
                for (size_t k = 0; k < i; ++k) again |= net(b) == net(s->store.places[k]);
            }
            s->store.places[i] = b;
            t.store.record.assign(b.begin(), b.begin() + pairing::kRecordBytes);
            t.start(w.now);
            t.snr = snr;
            w.timers.push_back(&t);
        }
        made.resize(channels.size());
        s->store.use = 0;
        s->start(w.now);
        w.lossPct = loss;
    }
    void off(size_t i, bool is = true) { timers[i]->deafUntil = is ? UINT32_MAX : 0; }
    base::Link* link(size_t i) { return s->crew->of(timers[i]->id); }
    bool up(size_t i) { return link(i) && link(i)->linkUp(w.now) && link(i)->boot() == timers[i]->boot; }
    bool allUp(uint32_t ms) {
        for (const uint32_t end = w.now + ms; w.now < end; w.step()) {
            bool all = true;
            for (size_t i = 0; i < timers.size(); ++i) all = all && (timers[i]->deafUntil == UINT32_MAX || up(i));
            if (all) return true;
        }
        return false;
    }
    std::function<void()> every;   // looked at each ms
    void step() {
        w.step();
        if (every) every();
        for (size_t i = 0; i < timers.size(); ++i) {
            const base::Link* l = link(i);
            Made& m = made[i];
            if (!l) continue;
            if (l->passRun() != m.run) m.run = l->passRun(), m.read = 0;
            for (; m.read < l->passCount(); ++m.read) {
                const base::StoredPass* q = l->pass(m.read + 1);
                const auto at = q ? m.passes.find(q->ms) : m.passes.end();
                if (at == m.passes.end()) {
                    ++twice;
                    continue;
                }
                waits.push_back(w.now - at->second);
                m.passes.erase(at);
            }
        }
    }
    // A drone each everyMs or so at each timer that is on.
    void fly(uint32_t ms, uint32_t everyMs) {
        for (const uint32_t end = w.now + ms; w.now < end;) {
            step();
            for (size_t i = 0; i < timers.size(); ++i) {
                if (timers[i]->deafUntil > w.now || rnd() % everyMs) continue;
                timers[i]->station->addPass(0, w.now, 900);
                made[i].passes[w.now] = w.now;
            }
        }
        for (const uint32_t end = w.now + 20000; w.now < end;) step();
    }
    size_t missing() const {
        size_t n = 0;
        for (const Made& m : made) n += m.passes.size();
        return n;
    }
    double at(double part) {
        std::sort(waits.begin(), waits.end());
        return waits.empty() ? 0 : waits[std::min(waits.size() - 1, (size_t)(part * (double)waits.size()))] / 1000.;
    }
    std::string timersApi() { return w.api(*s, "GET", "", 200, "/api/timers"); }
};

static void followed(unsigned loss, float snr) {
    for (unsigned n : {1u, 2u, 4u}) {
        Course c(std::vector<uint8_t>(n, 2), loss, snr);
        CHECK(c.allUp(60000));
        for (unsigned i = 0; i + 1 < n; ++i) CHECK(c.s->crew->id(i) == 12 + i);
        for (unsigned i = n - 1; i < base::Crew::kOthers; ++i) CHECK(!c.s->crew->link(i));   // no more links than timers
        c.fly(300000, 5000);
        c.waits.clear();   // from here on the pace is kept
        unsigned near = 0;   // with packets lost not all the time
        for (int i = 0; i < 10; ++i) c.fly(40000, 5000), near += c.s->crew->up();
        CHECK(!c.missing() && !c.twice && c.allUp(20000));
        CHECK(n > 1 && snr > 0 ? near >= (loss ? 7 : 10) : !near);
        printf("  %u timers followed at %s, %2u %% lost: a pass is here after %.2f s, 95 %% after %.2f s\n", n, n > 1 && snr > 0 ? "SF8" : "SF10", loss, c.at(.5), c.at(.95));
        for (size_t i = 0; i < n; ++i) {
            uint32_t ms;
            CHECK(c.link(i)->sentUpTo(&ms) && c.w.now - ms < 12000);
        }
    }
}


static std::string between(const std::string& s, const char* from, const char* to) {
    const size_t a = s.find(from);
    if (a == std::string::npos) return "";
    return s.substr(a, s.find(to, a) - a);
}

// The battery and the signal of each one: what it said last, how old that is
// tells, and null before it has said anything.
static void eachOnesLevels() {
    Course c({1, 1, 1});
    c.off(2);
    c.timers[0]->batPct = 81, c.timers[1]->batPct = 37, c.timers[1]->resting = true;
    CHECK(c.allUp(30000));
    c.w.run(12000);
    const auto entry = [&](size_t i) { return between(c.timersApi(), ("\"id\":\"" + idText(c.timers[i]->id)).c_str(), "}}") + "}}"; };
    CHECK(has(c.timersApi(), "\"near\":false,\"snr_floor\":-15.0,\"timers\":["));
    // As in its own state.
    std::string pct[2];
    for (size_t i = 0; i < 2; ++i) {
        const std::string e = entry(i), state = c.w.api(*c.s, "GET", "timer=" + idText(c.timers[i]->id), 200, "/api/state");
        pct[i] = between(e, "\"bat_pct\":", ",");
        CHECK(pct[i].size() > 10 && !has(pct[i], "null") && has(state, pct[i].c_str()));
        CHECK(has(e, "\"battery\":true,") && has(e, "\"source\":\"battery\",\"low\":false,\"turning_off\":false,"));
        CHECK(has(e, i ? "\"resting\":true," : "\"resting\":false,"));
        for (const char* way : {"\"to_timer\":{\"loss\":0,", "\"from_timer\":{\"loss\":0,"}) CHECK(has(e, way) && has(state, way));
        CHECK(std::atoi(between(e, "\"age\":", ",").c_str() + 6) < 5000);
    }
    CHECK(pct[0] != pct[1]);
    CHECK(has(entry(2), "\"up\":false") && has(entry(2), "\"age\":null,\"battery\":null,\"bat_pct\":null,\"charge\":null,\"source\":null,\"low\":null,\"turning_off\":null,"
                                                     "\"resting\":null,\"to_timer\":{\"loss\":null,\"rssi\":null,\"snr\":null},\"from_timer\":{\"loss\":null,\"rssi\":null,\"snr\":null}}"));
    // It goes: the last it said stays, and is older and older.
    c.off(1);
    c.w.run(60000);
    const std::string e = entry(1);
    CHECK(has(e, "\"up\":false") && has(e, pct[1].c_str()) && std::atoi(between(e, "\"age\":", ",").c_str() + 6) > 59000);
}

// A request says which timer it means. Another one is in use by then: it is
// refused, and nothing is done to that one.
static void whichTimer() {
    Course c({1, 1});
    CHECK(c.allUp(30000));
    FakeFlash flash(32);
    laps::Store store;
    CHECK(store.begin(flash, 42));
    while (store.wantsErase(4)) CHECK(store.eraseOne());
    for (unsigned i = 1; i <= 30; ++i) CHECK(store.write(laps::passRecord(9, i, 2, i * 1000u, 900, 5806)) == laps::Store::Wrote::Yes);
    Timer &in = *c.timers[c.s->store.use], &other = *c.timers[1 - c.s->store.use];
    in.laps = &store;
    const auto ask = [&](const char* method, const char* path, const std::string& form, int want) { return c.w.api(*c.s, method, form, want, path); };
    const std::string its = "timer=" + idText(in.id), others = "timer=" + idText(other.id), now = "\"timer_id\":\"" + idText(in.id) + "\"";
    for (const uint32_t end = c.w.now + 300000; c.w.now < end && !has(ask("GET", "/api/laps", its, 200), "\"laps\":30,\"all\":true");) c.w.run(100);
    const std::string clear = "clear=" + std::to_string(store.newest()) + "&area=" + std::to_string(store.area()) + "&";
    const auto refused = [&](const std::string& r, const char* why) { return has(r, why) && has(r, "\"other_timer\":true,") && has(r, now.c_str()); };
    for (const std::string& wrong : {others, std::string("timer="), std::string("timer=1234"), its + "0", std::string("timer=00000000")}) {
        for (const char* path : {"/api/laps", "/api/modes", "/api/time", "/api/ota"}) CHECK(refused(ask("GET", path, wrong, 400), "another timer is in use now"));
        CHECK(refused(ask("POST", "/api/laps", clear + wrong, 400), "another timer is in use now"));
        CHECK(refused(ask("POST", "/api/ota", "action=start&" + wrong, 400), "another timer is in use now"));
        CHECK(refused(ask("POST", "/api/ota", "action=cancel&" + wrong, 400), "another timer is in use now"));
        if (wrong != others) CHECK(refused(ask("POST", "/api/cmd", "cmd=stop&" + wrong, 400), "no such timer"));
    }
    CHECK(refused(ask("POST", "/api/laps", clear, 400), "need timer=<id>") && refused(ask("POST", "/api/ota", "action=start", 400), "need timer=<id>"));
    c.w.run(20000);
    CHECK(store.passes() == 30 && !store.clearing() && has(ask("GET", "/api/laps", its, 200), "\"clearing\":false"));
    for (const char* path : {"/api/laps", "/api/ota"}) CHECK(has(ask("GET", path, its, 200), now.c_str()));
    CHECK(has(ask("POST", "/api/ota", "action=start&" + its, 400), "\"error\":") && !has(ask("POST", "/api/ota", "action=start&" + its, 400), "other_timer"));
    // The one meant.
    CHECK(has(ask("POST", "/api/laps", clear + its, 200), "\"ok\":true"));
    for (const uint32_t end = c.w.now + 60000; c.w.now < end && !store.clearing();) c.w.run(100);
    CHECK(store.clearing());
}

// A round on another timer than the one in use keeps the radio here too.
static void roundBeside() {
    Course c({1, 1});
    CHECK(c.allUp(30000));
    Timer &in = *c.timers[c.s->store.use], &other = *c.timers[1 - c.s->store.use];
    const auto held = [&](bool on) {
        const char* why = c.s->gate().simAgainst(false, c.w.now);
        CHECK(on == !!c.s->crew->raceHold(c.w.now) && on == !!why && (!on || has(why, "on another timer")));
        const std::string ota = c.w.api(*c.s, "POST", "action=start&timer=" + idText(in.id), 400, "/api/ota");
        CHECK(on == has(ota, "on another timer"));
        for (const char* what : {"do=find", "do=aside", "do=forget&id=0000000B", "do=blink&id=0000000B"})
            if (on) CHECK(has(c.w.api(*c.s, "POST", what, 400), "on another timer"));
    };
    held(false);
    c.w.api(*c.s, "POST", "cmd=start&delay=2000&timer=" + idText(other.id), 200, "/api/cmd");
    held(true);   // before the timer has it, too
    other.inRound = true;
    c.w.run(10000);
    CHECK(c.s->crew->of(other.id)->race() == gate::kRaceRunning && c.s->link->race() == gate::kRaceStopped);
    held(true);
    c.w.api(*c.s, "POST", "cmd=stop&timer=" + idText(other.id), 200, "/api/cmd");
    other.inRound = false;
    c.w.run(10000);
    held(false);
    // Whoever wants to see it takes it in use.
    c.w.api(*c.s, "POST", "cmd=start&delay=2000&timer=" + idText(other.id), 200, "/api/cmd");
    other.inRound = true;
    c.w.run(10000);
    c.w.post(*c.s, "do=use&id=" + idText(other.id));
    CHECK(c.s->pairs->inUse() == other.id && !c.s->crew->raceHold(c.w.now) && c.s->link->raceHold());
}

// Another of those followed is taken in use, at any moment and again and again,
// while drones pass at all of them. Nobody loses the link by it, and every pass
// is here once. silent: the last of them is off, and in use at times too. round:
// one runs there, at one that is not in use until the end.
static void changedOver(unsigned n, unsigned loss, float snr, bool silent, bool round) {
    Course c(std::vector<uint8_t>(n, 2), loss, snr);
    if (silent) c.off(n - 1);
    CHECK(c.allUp(60000));
    c.w.run(20000);   // the races are read
    if (round) c.timers[n - 1]->inRound = true, c.w.run(6000);
    c.waits.clear();
    unsigned changes = 0, lost = 0, use = 0, near = 0;
    std::vector<uint32_t> run(n), boots(n);
    for (unsigned i = 0; i < n; ++i) run[i] = c.link(i)->passRun(), boots[i] = c.link(i)->boot();
    const uint32_t end = c.w.now + 600000;
    for (uint32_t next = c.w.now; c.w.now < end;) {
        c.step();
        near += c.s->crew->up();
        for (unsigned i = 0; i < n; ++i) {
            if (c.timers[i]->deafUntil <= c.w.now && rnd() % 5000 == 0) {
                c.timers[i]->station->addPass(0, c.w.now, 900);
                c.made[i].passes[c.w.now] = c.w.now;
            }
            if (silent && i == n - 1) continue;
            CHECK(c.link(i) && c.link(i)->passRun() == run[i] && c.link(i)->boot() == boots[i]);
            if (!c.link(i)->linkUp(c.w.now)) ++lost;
        }
        if (c.w.now < next) continue;
        // Soon after the one before it too: its answer is on the air then.
        next = c.w.now + (rnd() % 3 ? 1 + rnd() % 12000 : 1 + rnd() % 400);
        const unsigned among = n - round;
        use = (use + 1 + rnd() % (among - 1)) % among;
        std::vector<bool> up(n);
        for (unsigned i = 0; i < n; ++i) up[i] = c.up(i);
        c.w.post(*c.s, "do=use&id=" + idText(c.timers[use]->id));
        ++changes;
        CHECK(c.s->pairs->inUse() == c.timers[use]->id && c.link(use) == c.s->link.get());
        for (unsigned i = 0; i < n; ++i) CHECK(c.up(i) == up[i]);
        const std::string state = c.w.api(*c.s, "GET", "since=0", 200, "/api/state");
        CHECK(has(state, ("{\"via\":\"gate\",\"timer_id\":\"" + idText(c.timers[use]->id) + "\",\"run\":" + std::to_string(c.link(use)->passRun())).c_str()));
        CHECK(has(c.w.api(*c.s, "GET", "", 200, "/api/laps"), ("{\"timer_id\":\"" + idText(c.timers[use]->id) + "\"").c_str()));
    }
    for (const uint32_t to = c.w.now + 20000; c.w.now < to;) c.step();
    if (round) {   // to it, and then no other before the round is over
        c.w.post(*c.s, "do=use&id=" + idText(c.timers[n - 1]->id));
        CHECK(c.up(n - 1) && c.s->link->race() == gate::kRaceRunning);
        CHECK(has(c.w.api(*c.s, "POST", "do=use&id=" + idText(c.timers[0]->id), 400), "a race is running") && c.s->pairs->inUse() == c.timers[n - 1]->id);
    }
    CHECK(!c.missing() && !c.twice && changes > 80);
    CHECK(loss ? lost < 20000 : !lost);   // as often without a change: when they leave SF8 and one has not heard of it
    // What was sent before a change and said to be after it is counted once.
    if (!loss && snr > 5)
        for (unsigned i = 0; i < n - silent; ++i) CHECK(has(c.w.api(*c.s, "GET", "timer=" + idText(c.timers[i]->id), 200, "/api/state"), "\"to_timer\":{\"loss\":0,"));
    printf("  %u timers, %2u %% lost%s%s: %3u changes of the one in use, %2.0f %% of the time at SF8, a pass is here after %.2f s, 95 %% after %.2f s, the last after %.1f s\n", n, loss,
           silent ? ", one off" : "", round ? ", a round at one" : "", changes, near / 6000., c.at(.5), c.at(.95), c.at(1));
}

// What was asked of a timer goes to it, also if another one is in use before that.
static void changedWhileAsked() {
    Course c({1, 1});
    CHECK(c.allUp(30000));
    for (unsigned after = 0; after < 700; after += 23) {
        const unsigned at = (after / 23) % 2;
        const int had = c.timers[at]->done[5658 >> 8];
        c.w.api(*c.s, "POST", "timer=" + idText(c.timers[at]->id) + "&cmd=slot&seat=1&on=1&mhz=5658&t=" + std::to_string(900 + after), 200, "/api/cmd");
        c.w.run(after);
        c.w.post(*c.s, "do=use&id=" + idText(c.timers[c.s->pairs->inUse() == c.timers[0]->id]->id));
        c.w.run(5000);
        CHECK(!c.link(at)->failedCommands() && !c.link(at)->waits(gate::kCmdSetSlot) && c.timers[at]->done[5658 >> 8] == had + 1);
    }
}

// Who takes the laps from the link of the one in use: LiveTime and the
// goggles. Both timers have started as often, so their starts and the passes'
// numbers are the same, and the second one's clock is behind.
static void changedFor() {
    Course c({1, 1});
    c.timers[1]->boot = (uint16_t)(c.timers[0]->boot - 1);
    c.w.now += 100000;
    c.timers[1]->start(c.w.now);
    c.timers[1]->behindMs = 90000;
    c.timers[0]->seats[2].on = true, c.timers[0]->seats[2].mhz = 5658, c.timers[0]->seats[2].threshold = 900;
    c.timers[1]->seats[2] = c.timers[0]->seats[2], c.timers[1]->seats[2].mhz = 5880;
    CHECK(c.allUp(30000));
    c.w.run(15000);
    CHECK(c.link(0)->boot() == c.link(1)->boot());
    bridge::PassFeed feed;
    bridge::SeatSync sync;
    goggles::Goggles g;
    std::map<uint32_t, unsigned> fed[2];   // by when it was made
    std::map<uint32_t, unsigned> flown[2];  // while in use, or not: 1, 0
    bridge::Seat client[gate::kSeats];
    std::string text;
    uint32_t round = 0;
    const auto fly = [&](size_t i, bool counts) {
        c.timers[i]->station->addPass((uint8_t)(i + 1), c.w.now - c.timers[i]->behindMs, 900);
        flown[i][c.w.now] = counts;
    };
    const auto run = [&](uint32_t ms) {
        for (const uint32_t end = c.w.now + ms; c.w.now < end;) {
            c.w.step();
            base::Link& l = *c.s->link;
            sync.run(l, c.w.now, [&](unsigned i) { return client[i]; }, [&](unsigned i, const gate::Slot& q) { client[i] = {q.on, q.mhz, q.threshold, -1}; });
            feed.feed(l, c.w.now, true, [&](uint8_t seat, uint32_t age, uint16_t) { return ++fed[seat - 1][c.w.now - age], true; });
            g.follow(l, c.w.now);
            goggles::Uid to;
            uint8_t p[goggles::kMaxFrame];
            size_t n;
            if (c.w.now % 100 == 0)
                for (++round; g.next(c.w.now, round, &to, p, &n);) text.append((const char*)p, n);
        }
    };
    char out[2048];
    size_t len;
    bool save;
    run(1000);
    for (const char* form : {"pilot=anna&uid=2,0,0,0,0,1", "pilot=bo&uid=3,0,0,0,0,2", "seats=,anna,bo,,,,,", "min_lap=4000&max_lap=60000"})
        CHECK(g.api("POST", form, *c.s->link, c.w.now, nullptr, goggles::Radio{}, &save, out, sizeof out, &len) == 200);
    feed.connected(c.w.now);
    CHECK(client[2].mhz == 5658);
    size_t use = 0;
    for (int i = 0; i < 6; ++i) {
        for (int k = 0; k < 4; ++k) {
            fly(use, true);
            if (k < 2 * (i % 3)) fly(1 - use, false);   // more than at the one in use, or fewer
            run(5000 + (uint32_t)i * 10);
        }
        // The one in use has shown its laps, of 5 s, and nobody at the other one.
        CHECK(has(text, i ? "5.0" : "5.00") && client[2].mhz == (use ? 5880 : 5658));
        use = 1 - use;
        c.w.post(*c.s, "do=use&id=" + idText(c.timers[use]->id));
        text.clear();
        run(1000);
        CHECK(client[2].mhz == (use ? 5880 : 5658));
    }
    CHECK(!sync.toTimer());
    // A seat LiveTime has just changed was meant for the one before.
    c.timers[0]->done.clear(), c.timers[1]->done.clear();
    client[2].mhz = 5732;
    run(5);
    c.w.post(*c.s, "do=use&id=" + idText(c.timers[1 - use]->id));
    run(9000);
    CHECK(sync.toTimer() == 1 && c.timers[use]->done[5732 >> 8] == 1 && c.timers[1 - use]->done.empty() && client[2].mhz == (use ? 5658 : 5880));
    for (size_t i = 0; i < 2; ++i) {
        size_t want = 0;
        for (const auto& f : flown[i]) want += f.second;
        size_t good = 0;
        for (const auto& f : fed[i]) {
            const auto at = std::find_if(flown[i].begin(), flown[i].end(), [&](const auto& x) { return x.first + 60 > f.first && x.first < f.first + 60; });
            good += at != flown[i].end() && at->second && f.second == 1;
        }
        CHECK(want == 12 && good == want && fed[i].size() == want);
        if (good != want || fed[i].size() != want) printf("  timer %zu: %zu made while in use, %zu told once, %zu told\n", i, want, good, fed[i].size());
    }
}

// LiveTime is there while a timer is chosen that has yet to answer: the laps
// made there from then on are its, and none from before.
static void chosenUnheard() {
    enum { Stays, Back, Aside, Again, Restart };
    for (const unsigned loss : {0u, 20u})
        for (const uint8_t channel : {1, 3})   // on another one it is not followed until it is chosen
            for (const int what : {Stays, Back, Aside, Again, Restart}) {
                Course c({1, channel}, loss);
                c.off(1);
                CHECK(c.allUp(30000));
                bridge::PassFeed feed;
                std::map<uint16_t, unsigned> told;   // by its peak
                std::map<uint16_t, bool> flown;      // whether it is the client's
                bool connected = true;
                const auto run = [&](uint32_t ms) {
                    for (const uint32_t end = c.w.now + ms; c.w.now < end;) {
                        c.w.step();
                        if (!connected) feed.disconnected();
                        feed.feed(*c.s->link, c.w.now, true, [&](uint8_t, uint32_t, uint16_t peak) { return ++told[peak], true; });
                    }
                };
                const auto fly = [&](size_t i, bool counts) {
                    const uint16_t peak = (uint16_t)(900 + flown.size());
                    c.timers[i]->station->addPass((uint8_t)i, c.w.now, peak);
                    flown[peak] = counts;
                };
                const auto choose = [&](size_t i) { c.w.post(*c.s, "do=use&id=" + idText(c.timers[i]->id)); };
                feed.connected(c.w.now);
                run(1000);
                fly(0, true);
                fly(1, false);
                run(10000);
                fly(1, false);
                run(200);
                if (what == Aside) c.w.post(*c.s, "do=aside");
                else choose(1);
                run(1000);
                if (what == Back || what == Aside) {
                    // Chosen again before the other one has answered: as if it had never been left.
                    fly(0, true);
                    run(3000);
                    choose(0);
                    run(1000);
                    fly(0, true);
                } else {
                    if (what == Stays) fly(1, true);
                    if (what == Again || what == Restart) {
                        const bridge::Mark mark = feed.mark(0);
                        feed.disconnected();
                        connected = false;
                        run(1000);
                        if (what == Restart) c.s->start(c.w.now), feed = bridge::PassFeed(), feed.resume(mark);
                        run(1000);
                        feed.connected(c.w.now);
                        connected = true;
                    }
                    run(1000);
                    fly(1, true);
                    run(1000);
                    c.off(1, false);
                    run(9000);
                    fly(1, true);
                }
                run(40000);
                bool good = true;
                for (const auto& f : flown) good = good && told[f.first] == f.second;
                CHECK(good);
                if (!good) {
                    printf("  loss %u, channel %u, case %d:", loss, channel, what);
                    for (const auto& f : flown) printf(" %u of %d", told[f.first], f.second);
                    printf("; skipped %lu, lost %lu\n", (unsigned long)feed.skipped(), (unsigned long)feed.lost());
                }
            }
}

// Which are followed, and by whose link a request goes.
static void whichFollowed() {
    Course c({1, 1, 3, 1});
    CHECK(c.allUp(1) == false && !c.link(2));
    c.off(2);
    CHECK(c.allUp(30000));
    std::string all = c.timersApi();
    CHECK(has(all, "\"max\":4") && has(all, "{\"id\":\"0000000B\",\"name\":\"\",\"use\":true,\"why\":null,\"mine\":true,"));
    CHECK(has(all, "{\"id\":\"0000000D\",\"name\":\"\",\"use\":false,\"why\":\"channel\",\"mine\":true,") && has(all, "\"id\":\"0000000E\",\"name\":\"\",\"use\":false,\"why\":null,\"mine\":true,"));
    // Each has its own passes and commands. A page that waits is told of a pass
    // at another one than that in use, and of nothing else then.
    c.w.run(20000);
    const uint32_t quiet = c.s->crew->news(c.w.now), use = c.s->link->news(c.w.now);
    c.w.run(4000);
    CHECK(c.s->crew->news(c.w.now) == quiet);
    c.timers[1]->station->addPass(3, 4711, 900);
    const uint32_t had = c.link(1)->passCount();
    for (const uint32_t end = c.w.now + 4000; c.w.now < end && c.link(1)->passCount() == had;) {
        CHECK(c.s->crew->news(c.w.now) == quiet);
        c.w.step();
    }
    CHECK(c.link(1)->passCount() > had && c.s->crew->news(c.w.now) != quiet && c.s->link->news(c.w.now) == use);
    c.w.run(4000);
    CHECK(has(c.w.api(*c.s, "GET", "timer=0000000C&since=0", 200, "/api/state"), "4711"));
    CHECK(!has(c.w.api(*c.s, "GET", "since=0", 200, "/api/state"), "4711") && !has(c.w.api(*c.s, "GET", "timer=0000000E&since=0", 200, "/api/state"), "4711"));
    c.w.api(*c.s, "POST", "timer=0000000C&cmd=slot&seat=1&on=1&mhz=5658&t=900", 200, "/api/cmd");
    c.w.run(4000);
    CHECK(c.timers[1]->number && has(c.w.api(*c.s, "GET", "timer=0000000D", 400, "/api/state"), "no such timer"));
    c.w.api(*c.s, "GET", "timer=", 400, "/api/state");
    // Another one in use: it is followed no less, and so is the one before.
    c.w.post(*c.s, "do=use&id=0000000C");
    c.w.run(300);
    CHECK(c.link(1) == c.s->link.get() && c.link(0) && c.link(0) != c.s->link.get() && c.allUp(20000));
    // The one on the other channel in use: it is alone there.
    c.off(2, false);
    c.w.post(*c.s, "do=use&id=0000000D");
    c.w.run(300);
    CHECK(!c.s->crew->id(0) && !c.s->crew->id(1) && !c.s->crew->id(2));
    CHECK(c.w.linked(*c.s, *c.timers[2], 20000));
    // Forgotten: not followed any more.
    c.w.post(*c.s, "do=use&id=0000000B");
    c.off(2);
    CHECK(c.allUp(30000));
    c.w.post(*c.s, "do=forget&alone=1&id=0000000E");
    c.w.run(300);
    CHECK(!c.link(3) && c.link(1));
    c.w.run(3000);
    CHECK(c.up(0) && c.up(1));
}

// Pairs from before are on two channels. The timer in use is moved to where
// more of the others are, and is on one of the two channels stored here whatever happens.
struct Move : Course {
    using Course::Course;
    uint8_t channel(size_t i = 0) const { return s->store.places[i][5]; }
    uint8_t to(size_t i = 0) const { return s->store.places[i][pairing::kRecordBytes] >> 2; }
    uint8_t really(size_t i = 0) const { return timers[i]->store.record[5]; }
    bool known(size_t i = 0) const { return really(i) == channel(i) || (to(i) && really(i) == to(i)); }
    bool done() const { return !to() && really() == channel(); }
    int stores = 0;   // of another place for it, by the base station
    void go(uint32_t ms) {
        for (const uint32_t end = w.now + ms; w.now < end;) next();
    }
    void next() {
        const uint8_t was = to();
        step();
        stores += to() && !was;
        if (!known()) CHECK(known());
    }
    bool begins(uint32_t ms) {   // the base station has stored where it is to go
        for (const uint32_t end = w.now + ms; w.now < end && !to();) next();
        return to();
    }
    bool together(uint32_t ms) {
        for (const uint32_t end = w.now + ms; w.now < end; next())
            if (done() && channel() == channel(1) && up(0) && up(1)) return true;
        return false;
    }
};

static void moved(unsigned loss) {
    uint32_t most = 0;
    for (int i = 0; i < 8; ++i) {
        Move c({(uint8_t)(1 + i % 3), (uint8_t)(1 + (i + 1) % 3)}, loss);
        Timer& t = *c.timers[0];
        t.store.owner = "Kim", t.start(c.w.now);
        CHECK(c.w.linked(*c.s, t, 30000));
        c.w.post(*c.s, "do=owner&name=Kim");
        c.w.post(*c.s, "do=name&name=Gate");
        CHECK(has(c.timersApi(), "\"why\":\"channel\""));
        const uint32_t from = c.w.now;
        CHECK(c.together(loss ? 40 * 60000 : 40000));
        if (c.w.now - from > most) most = c.w.now - from;
        CHECK(c.channel() == 1 + (i + 1) % 3 && t.khz == pairing::khz(c.channel()) && !has(c.timersApi(), "\"why\":\"channel\""));
        CHECK(t.store.owner == "Kim" && has(c.w.get(*c.s), "\"name\":\"Gate\"") && c.w.carries(*c.s, t, (uint8_t)(70 + i)));
        // There it stays, also after a start of either, and whichever is in use.
        const int stores = c.stores;
        t.start(c.w.now), c.s->start(c.w.now);
        CHECK(c.together(30000));
        c.w.post(*c.s, "do=use&id=0000000C");
        c.go(60000);
        CHECK(c.up(0) && c.up(1) && c.stores == stores && c.channel(1) == 1 + (i + 1) % 3);
        c.fly(60000, 4000);
        CHECK(!c.missing() && !c.twice);
    }
    printf("  two timers from before are on one channel within %u s at %u %% lost\n", most / 1000, loss);
}

// Every packet of it lost, one or several in a row.
static void moveLost() {
    uint32_t most = 0;
    for (unsigned n : {1u, 2u, 4u, 9u})
        for (int first = 0; first < 14; ++first) {
            Move c({1, 3});
            CHECK(c.begins(60000));
            int at = 0;
            c.w.drops = [&](const World::Packet&) { return ++at > first && at <= first + (int)n; };
            const uint32_t from = c.w.now;
            CHECK(c.w.linked(*c.s, *c.timers[0], 30000));
            while (!(c.done() && at > first + (int)n && c.up(0)) && c.w.now - from < 90000) c.next();
            if (c.w.now - from > most) most = c.w.now - from;
            CHECK(c.done() && c.up(0) && c.together(15 * 60000) && c.channel() == 3);
        }
    printf("  a packet or nine lost while it is moved: it answers again within %u ms\n", most);
}

// Either end starts again, or both do, at any moment of it, at once or later.
static void moveCut() {
    unsigned there = 0, back = 0;
    uint32_t most = 0;
    for (int who = 1; who <= 3; ++who)
        for (uint32_t offMs : {0u, 20000u})
            for (uint32_t at = 0; at < 1400; at += 23) {
                Move c({1, 3});
                CHECK(c.begins(60000));
                c.go(at);
                Timer& t = *c.timers[0];
                if (who & 1) t.start(c.w.now), t.deafUntil = c.w.now + 300 + offMs;
                if (who & 2) c.s->start(c.w.now + (who == 2 ? offMs : 0));
                if (who == 2 && offMs) {   // nobody asks meanwhile
                    c.s->sim = true;
                    c.go(offMs);
                    c.s->sim = false;
                    c.s->start(c.w.now);
                }
                const uint32_t from = c.w.now;
                while (!(c.done() && c.up(0)) && c.w.now - from < 120000) c.next();
                if (c.w.now - from > most + offMs) most = c.w.now - from - offMs;
                CHECK(c.done() && c.up(0));
                ++(c.channel() == 3 ? there : back);
                if (at % 230 == 0) CHECK(c.together(12 * 60000) && c.channel() == 3);
            }
    CHECK(there && back);
    printf("  started again while it is moved: %u times it was there, %u times where it had been, found within %u ms\n", there, back, most);
}

// When it does not, and what the timer itself says to it.
static void notMoved() {
    const auto stays = [](Move& c, uint32_t ms) {
        c.go(ms);
        const bool ok = !c.stores && c.done() && c.channel() == 1 && c.really() == 1;
        if (!ok) printf("  it was moved\n");
        return ok;
    };
    const auto refused = [](Move& c, const char* why) {
        const uint8_t to = 3;
        CHECK(c.s->link->command(gate::kCmdMove, &to, 1, c.w.now, true));
        for (const uint32_t end = c.w.now + 6000; c.w.now < end;) c.step();
        CHECK(c.really() == 1 && has(c.w.api(*c.s, "GET", "since=0", 200, "/api/state"), why));
    };
    {   // a round
        Move c({1, 3});
        c.timers[0]->inRound = true;
        CHECK(stays(c, 90000));
        refused(c, "a round is staged or runs");
        c.timers[0]->inRound = false;
        CHECK(c.together(120000));
    }
    {   // practice: a pass now and then, and one that is not fetched yet
        Move c({1, 3});
        for (int i = 0; i < 12; ++i) {
            c.timers[0]->station->addPass(0, c.w.now, 900);
            CHECK(stays(c, 15000));
        }
        while (c.s->link->awaiting()) c.step();   // an answer on its way would bring the pass before the command goes
        c.timers[0]->station->addPass(0, c.w.now, 900);
        refused(c, "it has passes the base station does not have yet");
        CHECK(stays(c, 240000) && c.together(120000));   // five minutes after the last one
    }
    {   // new firmware at either end that may go back; an update
        Move c({1, 3});
        c.s->trial = true;
        CHECK(stays(c, 60000));
        c.s->trial = false;
        CHECK(c.together(60000));
        Move d({1, 3});
        d.timers[0]->slots.trial = true, d.timers[0]->start(d.w.now);
        while (d.timers[0]->device->onTrial() && d.w.now < 300000) d.next();   // the base station has it keep that
        CHECK(!d.stores && !d.timers[0]->device->onTrial() && d.together(60000));
    }
    {   // a value that is no channel of a pair's
        Move c({1, 3});
        for (uint8_t to : {(uint8_t)0, (uint8_t)4}) {
            CHECK(c.w.linked(*c.s, *c.timers[0], 20000) && c.s->link->command(gate::kCmdMove, &to, 1, c.w.now, true));
            c.w.run(3000);
            CHECK(c.really() == 1 && has(c.w.api(*c.s, "GET", "since=0", 200, "/api/state"), "a value is out of range"));
        }
    }
    {   // a guest there: neither end moves it until it is back
        Move c({1, 3});
        Set& other = c.w.add();
        CHECK(c.w.linked(*c.s, *c.timers[0], 20000) && c.w.lend(*c.timers[0], other, *c.s));
        c.timers[0]->inRound = true;
        c.s->sim = false;
        CHECK(stays(c, 90000) && has(c.w.get(*c.s), "\"guest\":{"));
        const uint8_t to = 3;
        CHECK(other.link->command(gate::kCmdMove, &to, 1, c.w.now, true));
        c.go(6000);
        CHECK(c.really() == 1 && c.timers[0]->keeper->guest() && has(c.w.api(other, "GET", "since=0", 200, "/api/state"), "only its owner may"));
        c.timers[0]->inRound = false;
        c.w.post(*c.s, "do=take");
        CHECK(c.together(180000));
    }
}

// Where to: what is held, which is in use, and which it is after.
static void whereTo() {
    struct { std::vector<uint8_t> on, then; } const from[] = {
        {{1, 2, 3, 2}, {2, 2, 3, 2}}, {{1, 1, 3}, {1, 1, 3}}, {{3, 1, 1}, {1, 1, 1}}, {{1, 2, 1, 2}, {1, 2, 1, 2}}, {{2, 2}, {2, 2}}, {{2}, {2}}};
    for (const auto& f : from) {
        Move c(f.on);
        for (const uint32_t end = c.w.now + 90000; c.w.now < end;) c.step();
        for (size_t i = 0; i < f.on.size(); ++i) CHECK(c.channel(i) == f.then[i] && !c.to(i));
        // Each once in use: all of its own are on one.
        for (size_t i = 0; i < f.on.size(); ++i) {
            char form[32];
            snprintf(form, sizeof form, "do=use&id=%08lX", (unsigned long)c.timers[i]->id);
            c.w.post(*c.s, form);
            for (const uint32_t end = c.w.now + 100000; c.w.now < end;) c.step();
        }
        for (size_t i = 0; i < f.on.size(); ++i) CHECK(c.channel(i) == c.channel() && c.really(i) == c.channel() && c.up(i));
    }
}

// An update takes the radio in the middle of it: nothing is settled before it is over.
static void moveUpdated() {
    unsigned moved = 0;
    for (uint32_t after = 0; after < 1500; after += 125) {
        Move c({1, 3});
        CHECK(c.begins(60000));
        c.go(after);
        const uint8_t was = c.channel(), to = c.to();
        c.s->fast = true, c.timers[0]->update(true, c.w.now);
        c.go(20000);
        c.s->fast = false, c.s->away = true;   // the timer waits for the next piece, and answers on everybody's
        unsigned elsewhere = 0;
        for (const uint32_t end = c.w.now + 20000; c.w.now < end; elsewhere += c.s->khz != pairing::khz(0)) c.next();
        CHECK(elsewhere < 500);
        c.s->away = false;
        CHECK(c.channel() == was && c.to() == to);
        c.timers[0]->update(false, c.w.now);
        // The word to move was on its way: it is there, or where it was and is left alone for a while.
        for (const uint32_t end = c.w.now + 60000; c.w.now < end && !(c.done() && c.up(0));) c.next();
        CHECK(c.done() && c.up(0));
        moved += c.really() == 3;
        if (c.really() == 3) CHECK(c.together(60000));
    }
    printf("  an update in the middle of a move: %u of 12 had moved before it\n", moved);
    CHECK(moved > 2 && moved < 12);
}

// The one in use has a guest, on another channel than its owner's: the
// others are asked all the same.
static bool visitsOn3(Course& c, Set& other, Timer& theirs) {
    const Bytes b = stored(theirs.id, 3);
    other.store.places[0] = b;
    theirs.store.record.assign(b.begin(), b.begin() + pairing::kRecordBytes);
    theirs.start(c.w.now), other.start(c.w.now);
    c.w.timers.push_back(&theirs);
    CHECK(c.w.linked(other, theirs, 20000));
    return c.w.lend(*c.timers[0], other, *c.s) && c.timers[0]->khz == pairing::khz(3);
}
static void guestBesideOthers() {
    for (unsigned loss : {0u, 15u}) {
        Move c({1, 1}, loss);
        CHECK(c.allUp(60000));
        Set& other = c.w.add();
        Timer theirs(50);
        CHECK(visitsOn3(c, other, theirs));
        c.timers[0]->inRound = true;
        c.s->sim = false;
        CHECK(c.w.linked(*c.s, *c.timers[1], 1) || c.w.until(*c.s, "\"guest\":{", wordOfGuestMs(loss)));
        for (const uint32_t end = c.w.now + 60000; c.w.now < end && !c.up(1);) c.step();
        unsigned down = 0, longest = 0, run = 0, n = 0, heard = 0;
        for (const uint32_t end = c.w.now + 1800000; c.w.now < end; ++n) {
            c.step();
            if (rnd() % 5000 == 0) c.timers[1]->station->addPass(0, c.w.now, 900), c.made[1].passes[c.w.now] = c.w.now;
            heard += c.s->link->guest().on;
            run = c.up(1) ? 0 : run + 1, down += run > 0, longest = std::max(longest, run);
        }
        printf("  a guest at one beside another timer, %u %% lost: that one is down %.1f %% of the time, at most %.0f s\n", loss, 100. * down / n, longest / 1000.);
        CHECK(heard && c.timers[0]->keeper->guest() && longest < 40000 && down < n / 10);
        for (const uint32_t end = c.w.now + 60000; c.w.now < end;) c.step();
        CHECK(c.made[1].passes.size() < 5);
    }
}

// Another one is put in use just as the one in use is found on another channel,
// with a question to a third on its way there: the radio is not kept waiting for that.
static void usedAsFound() {
    unsigned slow = 0;
    for (int i = 0; i < 30; ++i) {
        Move c({1, 1, 1});
        CHECK(c.allUp(60000));
        pairing::Record r;
        Bytes& b = c.timers[0]->store.record;
        CHECK(pairing::read(b.data(), b.size(), r));
        r.channel = 3;
        uint8_t raw[pairing::kRecordBytes];
        pairing::write(r, raw);
        b.assign(raw, raw + sizeof raw);
        c.timers[0]->start(c.w.now);
        for (const uint32_t end = c.w.now + 300000; c.w.now < end && c.channel() == 1;) c.step();
        CHECK(c.channel() == 3);
        for (int k = 0; k < 5 * i; ++k) c.step();
        c.w.post(*c.s, "do=use&id=0000000D");
        slow += !c.w.linked(*c.s, *c.timers[2], 20000);
    }
    CHECK(!slow);
}

// A friend's round is stopped, and that at once taken back: where the guest is, is not stored.
static void stopThenCancel() {
    unsigned back = 0;
    for (int i = 0; i < 40; ++i) {
        Move c({1, 1});
        CHECK(c.allUp(60000));
        Set& other = c.w.add();
        Timer theirs(50);
        CHECK(visitsOn3(c, other, theirs));
        c.timers[0]->inRound = true;
        c.s->sim = false;
        c.w.post(*c.s, "do=stop");
        for (const uint32_t end = c.w.now + 60000; c.w.now < end && c.timers[0]->keeper->guest();) c.step();
        CHECK(!c.timers[0]->keeper->guest());
        c.w.run(rnd() % 3);
        c.s->link->takeBack(base::Link::Take::No);
        for (const uint32_t end = c.w.now + 60000; c.w.now < end;) c.step(), back += !(c.channel() == 1);
        CHECK(c.channel() == 1 && c.up(0));
    }
    CHECK(!back);
}

// Somebody flies at the one beside it: it is not moved away from there.
static void notWhileFlownBeside() {
    Move c({1, 1, 3, 3}, 0, -2);   // too far for the faster speed
    c.w.post(*c.s, "do=use&id=0000000D");
    c.w.run(6000);
    c.w.post(*c.s, "do=use&id=0000000B");
    for (int i = 0; i < 16; ++i) c.timers[1]->station->addPass(0, c.w.now, 900), c.go(15000);
    CHECK(!c.stores && c.up(0) && c.up(1));
    c.go(240000);
    CHECK(!c.stores);
    c.go(120000);
    CHECK(c.stores == 1 && c.done() && c.channel() == 3);
}

// Not from beside one that answers to where nobody has been heard.
static void notFromCompany() {
    Move c({1, 1, 3, 3});
    c.off(2), c.off(3);
    c.go(180000);
    CHECK(!c.stores && c.up(0) && c.up(1));
    c.off(2, false), c.off(3, false);
    c.w.post(*c.s, "do=use&id=0000000D");
    CHECK(c.w.linked(*c.s, *c.timers[2], 20000));
    for (const uint32_t end = c.w.now + 200000; c.w.now < end;) c.step();
    for (size_t i = 0; i < 3; ++i) CHECK(c.channel(i) == 1 && c.up(i));
    // Nor to where they are put away since.
    Move d({1, 1, 3, 3});
    d.w.post(*d.s, "do=use&id=0000000D");
    d.go(6000);
    d.off(2), d.off(3);
    d.timers[0]->store.full = true;   // not before
    d.w.post(*d.s, "do=use&id=0000000B");
    d.go(1900000);
    d.timers[0]->store.full = false;
    d.timers[0]->start(d.w.now);
    d.go(120000);
    CHECK(d.channel() == 1 && d.done() && d.up(0) && d.up(1));
}

// One that will not or cannot: it is left alone for longer and longer, and it is in use as before.
static void moveFails() {
    Move c({1, 3});
    c.timers[0]->store.full = true;   // as older firmware, which does not know the command
    c.go(35 * 60000);
    printf("  a timer that refuses is asked %d times in 35 min\n", c.stores);
    CHECK(c.stores == 3 && c.done() && c.channel() == 1 && c.up(0));
    c.timers[0]->store.full = false;
    c.timers[0]->start(c.w.now);   // with other firmware, it may be
    CHECK(c.together(90000));
    // The base station cannot store where to, or that it is there.
    Move d({1, 3});
    d.s->store.full = true;
    d.go(60000);
    CHECK(d.really() == 1 && d.up(0));
    d.s->store.full = false;
    CHECK(d.together(11 * 60000));
    Move e({1, 3});
    CHECK(e.begins(60000));
    e.s->store.full = true;
    e.go(60000);
    CHECK(e.really() == 3 && e.channel() == 1 && e.to() == 3 && e.w.linked(*e.s, *e.timers[0], 5000));
    e.s->store.full = false;
    CHECK(e.together(60000));
    // Off meanwhile, and another one in use: found when it is on and in use again.
    Move f({1, 3});
    CHECK(f.begins(60000));
    while (f.really() != 3) f.next();
    f.off(0);
    f.w.post(*f.s, "do=use&id=0000000C");
    f.go(60000);
    CHECK(f.channel() == 1 && f.to() == 3 && f.channel(1) == 3 && !f.to(1) && f.up(1));
    f.off(0, false);
    f.w.post(*f.s, "do=use&id=0000000B");
    CHECK(f.together(60000) && f.channel() == 3);
}

// The radio changes channel in its own time, and its word that it has may be
// lost: an answer from where it was is not one from where it was to be. The
// timer refuses each time, and others answer on its channel meanwhile.
static void moveRefused() {
    static constexpr struct { unsigned ms, more, unsaid; } kRadios[] = {{0, 0, 0}, {6, 9, 0}, {8, 19, 0}, {3, 1, 1}};
    unsigned tries = 0;
    for (int i = 0; i < 16; ++i) {
        const auto& radio = kRadios[i % 4];
        Move c(i / 4 % 2 ? std::vector<uint8_t>{1, 1, 1, 3, 3, 3} : std::vector<uint8_t>{1, 1, 3, 3}, i / 8 ? 15 : 0);
        c.w.modemMs = radio.ms, c.w.modemMoreMs = radio.more, c.w.unsaidPct = radio.unsaid;
        c.w.post(*c.s, i / 4 % 2 ? "do=use&id=0000000E" : "do=use&id=0000000D");
        c.w.run(8000);
        c.w.post(*c.s, "do=use&id=0000000B");
        c.timers[0]->store.full = true;
        for (int k = 0; k < 12; ++k) {
            const bool told = c.begins(120000);
            tries += told;
            while (c.to() && c.known()) c.next();
            CHECK(c.known());
            if (!c.known()) return;
            c.w.run(rnd() % 1000);
            c.timers[0]->start(c.w.now);   // so that it is tried again
        }
        for (const uint32_t end = c.w.now + 60000; c.w.now < end && !(c.up(0) && c.done());) c.next();
        CHECK(c.done() && c.channel() == 1 && c.up(0));
    }
    printf("  refused %u times beside another timer, with a radio that takes its time: never looked for where it is not\n", tries);
    CHECK(tries > 120);
}

// Its flash fails after it has the new channel: it says no, and is there after its next start.
static void moveStoredLate() {
    for (uint32_t offMs : {0u, 300000u}) {
        Move c({1, 3});
        CHECK(c.begins(60000));
        Timer& t = *c.timers[0];
        t.store.full = true;
        c.go(20000);
        CHECK(c.done() && c.channel() == 1 && c.up(0));
        t.store.full = false;
        pairing::Record r;
        CHECK(pairing::read(t.store.record.data(), t.store.record.size(), r));
        r.channel = 3;
        uint8_t raw[pairing::kRecordBytes];
        pairing::write(r, raw);
        t.store.record.assign(raw, raw + sizeof raw);
        t.start(c.w.now), t.deafUntil += offMs;
        const uint32_t from = c.w.now;
        while (!c.up(0) && c.w.now - from < 900000) c.step();
        printf("  on a channel that the base station has not stored: found %u s after it is on\n", (c.w.now - from - offMs) / 1000);
        CHECK(c.up(0) && c.done() && c.channel() == 3 && c.together(60000));
    }
}


// Moved without a word of it, then used by a friend: its owner hears so, or has it back at once.
static void moveAndGuest() {
    unsigned back = 0, heard = 0;
    uint32_t most = 0;
    for (int i = 0; i < 20; ++i) {
        Move c({1, 3});
        CHECK(c.begins(60000));
        while (c.really() != 3) c.next();
        const std::vector<Bytes> had(std::begin(c.s->store.places), std::end(c.s->store.places));
        Set& other = c.w.add();
        c.s->sim = true;
        c.timers[0]->start(c.w.now);
        c.w.run(1000 + 37 * i);
        CHECK(c.w.lend(*c.timers[0], other, *c.s));
        c.timers[0]->inRound = true;
        std::copy(had.begin(), had.end(), c.s->store.places), c.s->sim = false, c.s->start(c.w.now);
        const uint32_t from = c.w.now;
        if (i % 2) {
            while (!has(c.w.get(*c.s), "\"guest\":{") && c.w.now - from < 300000) c.next();
            const bool there = has(c.w.get(*c.s), "\"guest\":{");
            heard += there && c.to() == 3;   // it answers its owner where the guest is, too: that settles nothing
            if (c.w.now - from > most) most = c.w.now - from;
            c.go(60000);
            CHECK(c.to() == 3);
        }
        c.w.post(*c.s, "do=stop");
        for (const uint32_t end = c.w.now + 65000; c.w.now < end && c.timers[0]->keeper->guest();) c.next();
        back += !c.timers[0]->keeper->guest();
        CHECK(c.together(120000));
    }
    printf("  a guest after a move that was not heard: %u of 20 back at the first try, the owner hears of it within %u s\n", back, most / 1000);
    CHECK(heard == 10 && back >= 19);
}

// At the edge of the range it is not sent to and fro.
static void moveAtTheEdge() {
    for (unsigned loss : {40u, 60u}) {
        Move c({1, 3}, loss);
        unsigned changes = 0;
        uint8_t was = c.really();
        for (const uint32_t end = c.w.now + 30 * 60000; c.w.now < end;) {
            c.next();
            if (c.really() != was) ++changes, was = c.really();
        }
        printf("  %u %% lost: tried %d times in 30 min, moved %u times\n", loss, c.stores, changes);
        CHECK(changes <= 1 && c.stores <= 3);
        c.w.lossPct = 0;
        c.go(20000);
        CHECK(c.together(6 * 3600000u) && c.channel() == 3);
    }
}

// Two sets in reach of each other, and both move their timers at the same time.
static void moveBeside(unsigned loss) {
    uint32_t most = 0;
    for (int i = 0; i < 9; ++i) {
        const uint8_t a = (uint8_t)(1 + i % 3), b = (uint8_t)(1 + i / 3);
        Move c({a, (uint8_t)(a % 3 + 1)}, loss);
        std::vector<std::unique_ptr<Timer>> theirs;
        Set& other = c.w.add();
        const uint8_t on[] = {b, (uint8_t)(b % 3 + 1)};
        for (unsigned k = 0; k < 2; ++k) {
            theirs.emplace_back(new Timer(77 + k));
            Timer& t = *theirs.back();
            const Bytes r = other.store.places[k] = stored(t.id, on[k]);
            t.store.record.assign(r.begin(), r.begin() + pairing::kRecordBytes);
            t.start(c.w.now);
            c.w.timers.push_back(&t);
        }
        other.store.use = 0;
        other.start(c.w.now);
        const auto fine = [&] {
            for (unsigned k = 0; k < 2; ++k) {
                const base::Link* l = other.crew->of(77 + k);
                if (!l || !l->linkUp(c.w.now) || theirs[k]->store.record[5] != on[1]) return false;
            }
            return c.done() && c.channel() == c.channel(1) && c.up(0) && c.up(1);
        };
        const uint32_t from = c.w.now;
        while (!fine() && c.w.now - from < 60 * 60000) c.next();
        CHECK(fine());
        if (c.w.now - from > most) most = c.w.now - from;
        c.fly(60000, 5000);
        CHECK(!c.missing() && !c.twice);
    }
    printf("  two sets that both move a timer are all there within %u s at %u %% lost\n", most / 1000, loss);
}

// More are held than there is room for: those that are on are found.
static void moreThanRoom() {
    Course c(std::vector<uint8_t>(8, 1));
    for (size_t i = 1; i < 8; ++i)
        if (i != 5 && i != 7) c.off(i);
    CHECK(c.allUp(120000) && c.up(5) && c.up(7));
    CHECK(has(c.timersApi(), "\"why\":\"room\""));
    c.waits.clear();
    c.fly(120000, 5000);
    CHECK(!c.missing() && c.up(5) && c.up(7));
    // One more comes on.
    c.off(2, false);
    CHECK(c.allUp(150000) && c.up(2));
}

// Memory for two beside the one in use, and three are on: the third is told
// about, and the laps of the others go on.
static void shortOfMemory() {
    heap = base::Crew::kLeaveBytes + 3 * sizeof(base::Link) - 1;
    Course c(std::vector<uint8_t>(4, 1));
    heapOf = c.s->crew.get();
    const auto count = [&] {
        unsigned n = 0;
        for (size_t i = 0; i < 4; ++i) n += c.up(i);
        return n;
    };
    c.w.run(30000);
    CHECK(count() == 3 && c.up(0) && has(c.timersApi(), "\"use\":false,\"why\":\"memory\",\"mine\":true,") && !has(c.timersApi(), "\"room\""));
    c.waits.clear();
    size_t made = 0;
    for (const uint32_t end = c.w.now + 120000; c.w.now < end; c.step())
        for (size_t i = 0; i < 4; ++i)
            if (c.up(i) && rnd() % 5000 == 0) c.timers[i]->station->addPass(0, c.w.now, 900), c.made[i].passes[c.w.now] = c.w.now, ++made;
    for (const uint32_t end = c.w.now + 20000; c.w.now < end;) c.step();
    CHECK(made > 30 && !c.missing() && !c.twice && count() == 3 && freeBytes() >= base::Crew::kLeaveBytes);
    // One that is off gives its place to the next: that takes no more.
    size_t out = 1;
    while (c.up(out)) ++out;
    c.off(out == 1 ? 2 : 1);
    for (const uint32_t end = c.w.now + 150000; c.w.now < end && !c.up(out);) c.w.run(100);
    CHECK(c.up(out) && freeBytes() >= base::Crew::kLeaveBytes);
    // There is memory again.
    c.off(out == 1 ? 2 : 1, false);
    ++heap;
    CHECK(c.allUp(60000) && count() == 4 && !has(c.timersApi(), "memory"));
    heap = SIZE_MAX, heapOf = nullptr;
}

// Timers that are off, and on again: how soon each is followed, in ms.
static uint32_t onAgain(Course& c, size_t i, uint32_t ms) {
    const uint32_t from = c.w.now;
    while (!c.up(i) && c.w.now - from < ms) {
        c.step();
        for (size_t k = 0; k < c.timers.size(); ++k)
            if (c.up(k) && rnd() % 3000 == 0) c.timers[k]->station->addPass(0, c.w.now, 900), c.made[k].passes[c.w.now] = c.w.now;
    }
    CHECK(c.up(i));
    return c.w.now - from;
}
static void offAndOn() {
    const auto say = [](const char* what, unsigned n, std::vector<uint32_t> ms, uint32_t half, uint32_t most) {
        std::sort(ms.begin(), ms.end());
        printf("  %s (%u): on again and followed after %.1f s, at most %.1f s\n", what, n, ms[ms.size() / 2] / 1000., ms.back() / 1000.);
        CHECK(ms[ms.size() / 2] <= half && ms.back() <= most);
    };
    // Two that fly at the faster speed, and two that are off. n: the radio's time to change its speed.
    // It takes any time up to one round of looks: half of six says little.
    std::vector<uint32_t> all;
    for (uint32_t modem : {10u, 150u, 400u}) {
        std::vector<uint32_t> took;
        for (int k = 0; k < 6; ++k) {
            Course c(std::vector<uint8_t>(4, 2));
            c.w.modemMs = modem;
            CHECK(c.allUp(60000));
            c.fly(40000, 3000);
            c.off(2), c.off(3);
            c.fly(60000 + rnd() % 15000, 3000);
            CHECK(c.s->crew->up());
            c.off(2 + k % 2, false);
            took.push_back(onAgain(c, 2 + k % 2, 60000));
        }
        say("two off beside two at the faster speed, ms to change it", modem, took, 25000, 25000);
        all.insert(all.end(), took.begin(), took.end());
    }
    say("all of these", (unsigned)all.size(), all, 15000, 25000);
    // The one in use, beside others that fly. n: per cent lost.
    for (const bool trial : {false, true})
        for (unsigned loss : {0u, 10u}) {
            std::vector<uint32_t> took;
            for (int k = 0; k < 12; ++k) {
                Course c(std::vector<uint8_t>(k % 2 ? 4 : 2, 2), loss, k / 2 % 2 ? 9 : -4);
                CHECK(c.allUp(60000));
                c.fly(20000, 5000);
                c.off(0);
                c.fly(60000 + rnd() % 15000, 5000);
                c.timers[0]->slots.trial = trial;   // on everybody's channel
                c.timers[0]->start(c.w.now);
                took.push_back(onAgain(c, 0, 60000));
            }
            say(trial ? "the one in use, with new firmware on trial, per cent lost" : "the one in use, per cent lost", loss, took, loss ? 7000 : 5000, loss ? 20000 : 9000);
        }
    // Eight are held, and three on.
    for (unsigned loss : {0u, 10u}) {
        Course c(std::vector<uint8_t>(8, 2), loss);
        for (size_t i = 3; i < 8; ++i) c.off(i);
        CHECK(c.allUp(120000));
        c.fly(30000, 5000);
        c.waits.clear();
        unsigned gone = 0;
        for (const uint32_t from = c.w.now; c.w.now - from < 600000;) {
            c.step();
            for (size_t i = 0; i < 3; ++i) {
                gone += !c.link(i);
                if (rnd() % 5000 == 0) c.timers[i]->station->addPass(0, c.w.now, 900), c.made[i].passes[c.w.now] = c.w.now;
            }
        }
        printf("  eight held and three on, %u %% lost: a pass is here after %.1f s, 95 %% after %.1f s, all after %.1f s\n", loss, c.at(.5), c.at(.95), c.at(1));
        CHECK(!gone && c.at(.5) < 1 && c.at(.95) < 3 && c.at(1) < (loss ? 15 : 3));
        c.off(6, false);
        say("one more of the eight, per cent lost", loss, {onAgain(c, 6, 200000)}, 100000, 100000);
    }
}

// Passes at every timer more often than it is asked, and then one end starts
// again: the base station still gets each one's status, without which it shows
// neither the round nor the battery.
static void statusBesidePasses() {
    for (const bool base : {false, true})
        for (unsigned n : {1u, 4u})
            for (unsigned loss : {0u, 10u}) {
                uint32_t most = 0;
                size_t missing = 0;
                for (int k = 0; k < 2; ++k) {
                    Course c(std::vector<uint8_t>(n, 2), loss, -2);
                    CHECK(c.allUp(60000));
                    const uint32_t everyMs = n > 1 ? 700 : 200;
                    uint32_t from = 0;
                    const auto pass = [&](size_t i) {
                        const uint32_t ms = c.w.now + (uint32_t)i;
                        if (ms % everyMs) return;
                        c.timers[i]->station->addPass(0, c.w.now, 900);
                        if (from) c.made[i].passes[c.w.now] = c.w.now;
                    };
                    const auto run = [&](uint32_t ms, bool until) {
                        for (const uint32_t end = c.w.now + ms; c.w.now < end;) {
                            c.step();
                            for (size_t i = 0; i < n; ++i) pass(i);
                            bool all = until;
                            for (size_t i = 0; i < n; ++i) all = all && c.link(i) && c.link(i)->haveStatus() && c.link(i)->boot() == c.timers[i]->boot;
                            if (all) return true;
                        }
                        return false;
                    };
                    run(10000, false);
                    if (base) c.s->start(c.w.now);
                    else
                        for (auto& t : c.timers) t->start(c.w.now);
                    from = c.w.now;
                    CHECK(run(60000, true));
                    most = std::max(most, c.w.now - from);
                    run(20000, false);
                    for (const uint32_t end = c.w.now + 20000; c.w.now < end;) c.step();
                    missing += c.missing();
                }
                printf("  passes for every poll and %s starts again, %u timers, %2u %% lost: every status after at most %.1f s\n", base ? "the base station" : "each timer", n, loss, most / 1000.);
                CHECK(!missing);
            }
}

// A request over USB: the fields of the address and of the body.
static void overUsb() {
    const auto is = [](const char* line, const char* method, const char* path, const char* form) {
        char l[80];
        snprintf(l, sizeof l, "%s", line);
        const base::UsbRequest r(l);
        CHECK(r.good() && !strcmp(r.method, method) && !strcmp(r.path, path) && !strcmp(r.form, form));
    };
    is("GET /api/state", "GET", "/api/state", "");
    is("GET /api/state?since=0", "GET", "/api/state", "since=0");
    is("POST /api/cmd cmd=start", "POST", "/api/cmd", "cmd=start");
    is("POST /api/cmd?timer=0000000C cmd=start&by=3", "POST", "/api/cmd", "timer=0000000C&cmd=start&by=3");
    is("POST /api/cmd name=who?", "POST", "/api/cmd", "name=who?");
    char none[] = "GET";
    CHECK(!base::UsbRequest(none).good());

    // As they come: a line is done as it was sent, or not at all.
    using base::UsbLines;
    static UsbLines lines;
    const auto sent = [](const std::string& text) {
        for (char c : text) CHECK(lines.add(c) == UsbLines::Got::More);
        return lines.add('\n');
    };
    CHECK(sent("GET /api/state\r") == UsbLines::Got::Line && !strcmp(lines.line(), "GET /api/state"));
    std::string most = "POST /api/splits?timer=0000000C boot=65535&out=";
    for (unsigned i = 0; i < course::kOut; ++i) most += (i ? ",7:" : "7:") + std::to_string(4294967295u - i);
    CHECK(most.size() == 566 && sent(most) == UsbLines::Got::Line && most == lines.line());
    const std::string fits = "POST /api/cmd " + std::string(UsbLines::kMost - 14, 'x');
    CHECK(sent(fits) == UsbLines::Got::Line && fits == lines.line());
    for (size_t over : {1, 2, 5000}) CHECK(sent(fits + std::string(over, '0')) == UsbLines::Got::TooLong);
    CHECK(sent("passthrough") == UsbLines::Got::Line && !strcmp(lines.line(), "passthrough"));   // the next one is whole
    CHECK(sent("") == UsbLines::Got::Line && !*lines.line());
}

// One silent, one that starts again, and the one in use gone.
static void othersGoOn() {
    sameNumbers();
    double base[2] = {};
    for (int silent : {0, 1, 2}) {   // which: none, another one, the one in use
        double half = 0, most = 0;
        for (int k = 0; k < 3; ++k) {
            Course c(std::vector<uint8_t>(silent ? 4 : 3, 2));
            CHECK(c.allUp(60000));
            c.fly(60000, 3000);
            if (silent) c.off(silent == 1 ? 2 : 0);
            c.fly(60000, 5000);
            c.waits.clear();
            c.fly(600000, 5000);
            for (size_t i = 0; i < c.timers.size(); ++i) CHECK(c.timers[i]->deafUntil == UINT32_MAX || (c.up(i) && c.made[i].passes.empty()));
            half += c.at(.5) / 3, most += c.at(.95) / 3;
            // It comes back.
            if (silent) {
                c.off(silent == 1 ? 2 : 0, false);
                CHECK(c.allUp(80000));
            }
        }
        if (!silent) base[0] = half, base[1] = most;
        printf("  3 timers followed%s: half %.2f s, 95 %% %.2f s\n", silent == 1 ? ", and one that is off" : silent ? ", and the one in use is off" : "", half, most);
        const char* const which[] = {"3 timers followed", "3 followed, one more is off", "3 followed, the one in use is off"};
        figure((std::string(which[silent]) + ": half of the passes are here after, s").c_str(), half);
        figure((std::string(which[silent]) + ": 95 % are, s").c_str(), most);
        // The one in use is looked for at the usual speed, and often: a pass waits for a look at most.
        if (silent == 2) CHECK(half <= base[0] * 1.3 && most <= base[1] + .5);
        else CHECK(half <= base[0] * 1.1 && most <= base[1] * 1.15);
    }
    Course c(std::vector<uint8_t>(4, 2));
    CHECK(c.allUp(60000));
    c.fly(60000, 3000);
    c.timers[1]->start(c.w.now);
    c.timers[0]->start(c.w.now);
    CHECK(c.allUp(20000));
    c.fly(60000, 3000);
    CHECK(!c.missing() && !c.twice);
}

// Two base stations with three timers each on one channel, each with the one in
// use off: looking for it takes neither the other's place in the ring nor its own.
// 95 % of the passes are here within a few seconds. The slowest one takes 8 s in
// half of the sets of random numbers, and half a minute in the worst: run.sh sets 32.
static void besideAnotherSet() {
    sameNumbers();
    for (unsigned loss : {0u, 10u}) {
        double down = 0, n = 0;
        std::vector<uint32_t> waits;
        uint32_t gone = 0, late = 0;   // the longest that a link was down, and that a pass was not here
        for (int k = 0; k < 6; ++k) {
            uint32_t upMs[2][3] = {};
            Course c(std::vector<uint8_t>(3, 2), loss);
            std::vector<std::unique_ptr<Timer>> theirs;
            Set& other = c.w.add();
            other.store.use = 0;
            for (unsigned i = 0; i < 3; ++i) {
                theirs.emplace_back(new Timer(77 + i));
                Timer& t = *theirs.back();
                const Bytes b = other.store.places[i] = stored(t.id, 2);
                t.store.record.assign(b.begin(), b.begin() + pairing::kRecordBytes);
                t.start(c.w.now);
                c.w.timers.push_back(&t);
            }
            other.start(c.w.now);
            c.allUp(90000);
            c.fly(60000, 5000);
            c.off(0), theirs[0]->deafUntil = UINT32_MAX;
            for (auto& set : upMs)
                for (uint32_t& ms : set) ms = c.w.now;
            const auto silence = [&](unsigned set, unsigned i, bool up) {
                if (up) upMs[set][i] = c.w.now;
                gone = std::max(gone, c.w.now - upMs[set][i]);
            };
            c.every = [&] {
                for (unsigned i = 1; i < 3; ++i) {
                    const base::Link* l = other.crew->of(77 + i);
                    silence(0, i, c.up(i)), silence(1, i, l && l->linkUp(c.w.now));
                }
            };
            c.fly(20000, 5000);
            c.waits.clear();
            for (const uint32_t from = c.w.now; c.w.now - from < 200000;) {
                c.step();
                for (unsigned i = 1; i < 3; ++i) {
                    if (rnd() % 5000 == 0) c.timers[i]->station->addPass(0, c.w.now, 900), c.made[i].passes[c.w.now] = c.w.now;
                    if (rnd() % 5000 == 0) theirs[i]->station->addPass(0, c.w.now, 900);
                    if (c.w.now % 100) continue;
                    const base::Link* l = other.crew->of(77 + i);
                    down += !c.up(i) + !(l && l->linkUp(c.w.now)), n += 2;
                }
            }
            for (const auto& m : c.made)
                if (!m.passes.empty()) late = std::max(late, c.w.now - m.passes.begin()->first);
            waits.insert(waits.end(), c.waits.begin(), c.waits.end());
        }
        std::sort(waits.begin(), waits.end());
        const double half = waits.empty() ? 99 : waits[waits.size() / 2] / 1000.;
        const std::string at = "beside another set, both with the timer in use off, " + std::to_string(loss) + " % lost: ";
        figure((at + "a link of either set is down, % of the time").c_str(), 100 * down / n);
        figure((at + "the longest it is, from the moment they are switched off, s").c_str(), gone / 1000.);
        figure((at + "half of the passes are here after, s").c_str(), half);
        figure((at + "95 % are, s").c_str(), waits.empty() ? 99 : waits[waits.size() * 95 / 100] / 1000.);
        figure((at + "the slowest takes at least, s").c_str(), std::max(late, waits.empty() ? 0 : waits.back()) / 1000.);
        printf("  beside another set, both with the timer in use off, %u %% lost: a link is down %.1f %% of the time, a pass is here after %.2f s\n", loss, 100 * down / n, half);
        CHECK(down / n < (loss ? .05 : .02) && half < (loss ? 1.7 : 1.2));
        CHECK(!waits.empty() && waits[waits.size() * 95 / 100] < (loss ? 7500 : 4500));
    }
}

// Several near the base station go to the faster speed together, and back
// together, whatever ends it: nobody is left at the other one for long.
static void fasterTogether() {
    sameNumbers();
    const auto near = [](Course& c) { return c.s->crew->up(); };
    // From the passes on, so long until they are there; and until all are back and stay.
    const auto goes = [&](Course& c, uint32_t ms) {
        const uint32_t from = c.w.now;
        c.timers[0]->station->addPass(0, from, 900);
        c.made[0].passes[from] = from;
        while (!near(c) && c.w.now - from < ms) c.step();
        for (uint32_t i = 0; i < 300; ++i) c.step();
        const uint32_t at = c.w.now;
        const bool there = near(c);
        for (const auto& t : c.timers) CHECK(t->deafUntil == UINT32_MAX || t->speed.sf == air::kNear.sf);
        if (overSets) {
            const auto all = [&] { return std::all_of(c.timers.begin(), c.timers.end(), [](const auto& t) { return t->deafUntil == UINT32_MAX || t->speed.sf == air::kNear.sf; }); };
            while (near(c) && !all() && c.w.now - at < 60000) c.step();
            const bool together = there && near(c) && all();
            figure("each change to the faster speed: 1 when it was given up, or never came", !together);
            if (together) figure("each change to the faster speed: the last timer is there after the base station by, s (0.3: or less)", (c.w.now - at + 300) / 1000.);
        }
        return near(c);
    };
    const auto back = [&](Course& c, uint32_t ms) {
        for (const uint32_t from = c.w.now; c.w.now - from < ms;) {
            c.step();
            bool all = !c.s->crew->up();
            for (size_t i = 0; i < c.timers.size(); ++i) all &= c.timers[i]->deafUntil == UINT32_MAX || (c.up(i) && c.link(i)->heardWithin(c.w.now, 1500) && c.timers[i]->speed.sf == air::kModulation.sf);
            if (all) return (int)(c.w.now - from);
        }
        return -1;
    };
    {   // the signal of one fades, or is gone all of a sudden
        int most = 0, others = 0;
        for (int i = 0; i < 20; ++i) {
            Course c(std::vector<uint8_t>(i % 2 ? 4 : 2, 2), i % 3 ? 10 : 0);
            CHECK(c.allUp(60000) && goes(c, 40000) && has(c.timersApi(), "\"near\":true"));
            c.fly(30000, 3000);
            CHECK(c.w.lossPct || near(c));
            if (!near(c)) CHECK(goes(c, 60000));
            c.timers[i / 2 % 2]->snr = i < 10 ? -7 : -12;
            const size_t weak = (size_t)(i / 2 % 2);
            const uint32_t from = c.w.now;
            bool all = false;
            while (!all && c.w.now - from < 20000) {
                c.step();
                all = !near(c);
                for (size_t k = 0; k < c.timers.size(); ++k) all &= k == weak || (c.up(k) && c.link(k)->heardWithin(c.w.now, 1500) && c.timers[k]->speed.sf == air::kModulation.sf);
            }
            CHECK(all);
            others = std::max(others, (int)(c.w.now - from));
            const int ms = back(c, 60000);   // asked every 15 s, and one in five of those is lost
            most = ms > most ? ms : most;
            CHECK(ms >= 0);
            c.fly(120000, 3000);
            CHECK(!near(c) && !c.twice && !c.missing());   // the others wait for it
        }
        printf("  one timer's signal gone: the others are back at the usual speed within %d ms, and that one %d ms later\n", others, most);
    }
    {   // one with a weak signal is lost for a while: the others do not leave it
        Course c(std::vector<uint8_t>(3, 2));
        c.timers[1]->snr = -6;
        CHECK(c.allUp(60000));
        c.fly(30000, 3000);
        unsigned left = 0, down = 0;
        const auto fly = [&](uint32_t ms) {
            for (const uint32_t end = c.w.now + ms; c.w.now < end; left += near(c), down += !c.up(1)) {
                c.step();
                for (size_t i = 0; i < 3; i += 2)
                    if (rnd() % 3000 == 0) c.timers[i]->station->addPass(0, c.w.now, 900), c.made[i].passes[c.w.now] = c.w.now;
            }
        };
        c.timers[1]->deafUntil = c.w.now + 20000;
        fly(20000);
        CHECK(!left && down > 10000);
        fly(22000);   // one that is off is asked every 15 s
        CHECK(!left && c.up(1));
        // It is off: they wait no longer.
        c.off(1);
        fly(80000);
        CHECK(near(c));
    }
    {   // one starts again; one is off, and on again
        Course c(std::vector<uint8_t>(3, 2));
        CHECK(c.allUp(60000) && goes(c, 40000));
        c.timers[1]->start(c.w.now);
        CHECK(back(c, 15000) >= 0 && goes(c, 40000));
        c.off(2);
        CHECK(back(c, 15000) >= 0 && goes(c, 60000));
        c.off(2, false);
        c.w.run(1);
        const uint32_t from = c.w.now;
        CHECK(c.allUp(40000));
        printf("  one that is on again beside two at the faster speed: found after %u ms\n", c.w.now - from);
        CHECK(goes(c, 60000) && c.up(2));
        // The base station starts again.
        c.s->start(c.w.now);
        c.s->speed = Speed();
        CHECK(c.allUp(20000) && goes(c, 40000));
        // Something else needs the radio.
        c.w.post(*c.s, "do=find");
        c.w.run(200);
        CHECK(!near(c) && c.w.until(*c.s, "\"left_s\":0", pairing::kFindMs + 1000));
        c.w.post(*c.s, "do=cancel");
        CHECK(c.allUp(20000) && goes(c, 60000));
        // Nobody flies.
        c.w.run(320000);
        CHECK(!near(c) && c.allUp(10));
        CHECK(goes(c, 40000));
        // One alone has no use for it.
        c.off(1), c.off(2);
        CHECK(back(c, 15000) >= 0);
        c.fly(60000, 3000);
        CHECK(!near(c) && c.up(0));
    }
    // One that does not say it can, as firmware from before, keeps all of them at the usual speed.
    for (size_t i = 0; i < 3; ++i) {
        Course c(std::vector<uint8_t>(3, 2));
        CHECK(c.allUp(60000) && goes(c, 40000));
        Timer& t = *c.timers[i];
        t.goesNear = false;
        t.start(c.w.now);
        CHECK(back(c, 15000) >= 0 && c.up(i) && !c.link(i)->goesNear());
        unsigned wrong = 0;
        for (const uint32_t from = c.w.now; c.w.now - from < 90000;) {
            c.fly(1000, 1000);
            wrong += near(c) || c.s->speed.sf != air::kModulation.sf;
        }
        CHECK(!wrong && !c.missing() && !c.twice && c.up(0) && c.up(1) && c.up(2));
        t.goesNear = true;
        t.start(c.w.now);
        CHECK(goes(c, 60000) && c.link(i)->goesNear());
        if (i) continue;
        // The one in use in update mode: the radio is the update's, and the others are not asked.
        t.update(true, c.w.now);
        for (const uint32_t from = c.w.now; (near(c) || c.s->speed.sf != air::kModulation.sf) && c.w.now - from < 15000;) c.step();
        for (const uint32_t from = c.w.now; c.w.now - from < 60000;) c.step(), wrong += near(c) || c.s->speed.sf != air::kModulation.sf;
        CHECK(!wrong && c.up(0));
        t.update(false, c.w.now);
        CHECK(c.allUp(60000) && goes(c, 60000));
    }
    // Another set starts on the channel, and it could not hear this one.
    uint32_t most = 0, least = UINT32_MAX;
    for (int i = 0; i < 20; ++i) {
        Course c(std::vector<uint8_t>(i % 2 ? 4 : 2, 2));
        CHECK(c.allUp(60000) && goes(c, 40000));
        c.w.run(rnd() % 40000);
        Timer t(77);
        Set& other = c.w.add();
        const Bytes b = stored(77, 2);
        other.store.places[0] = b, other.store.use = 0;
        t.store.record.assign(b.begin(), b.begin() + pairing::kRecordBytes);
        t.start(c.w.now);
        c.w.timers.push_back(&t);
        other.start(c.w.now);
        const uint32_t from = c.w.now;
        while (!other.link->linkUp(c.w.now) && c.w.now - from < 120000) c.w.step();
        const uint32_t ms = c.w.now - from;
        most = ms > most ? ms : most, least = ms < least ? ms : least;
        CHECK(ms < 90000);
        c.fly(60000, 3000);
        CHECK(!near(c) && c.up(0) && c.up(1) && other.link->linkUp(c.w.now) && !c.missing());
    }
    printf("  another set starts beside two or four at the faster speed: it has its timer within %u to %u ms\n", least, most);
}

int main(int argc, char** argv) {
    load("test_key.pub", key, sizeof key);
    load("full.manifest", manifest, sizeof manifest);
    if (argc > 1) {   // for over_sets.py: the tests with close limits, with that set of random numbers
        overSets = true;
        rndStart = kNumbers ^ (uint32_t)atoi(argv[1]) * 2654435761u;
        if (argc > 2) {   // whose the timer is, whatever the numbers: these must hold with all
            rndNow = rndStart;
            for (unsigned loss : {0, 15, 30}) takenOver(loss), anythingGoes(loss);
            guests(0), guests(15), onlyOwn(0), onlyOwn(15), friendsNear(0), friendsNear(15);
            takeOverUnheard(), neverMet(), restartInTheirRound(), manyUnderFriends();
            return fails != 0;
        }
        othersGoOn();
        besideAnotherSet();
        fasterTogether();
        return 0;
    }
    whole(0);
    whole(10);
    tryAgain();
    inUpdateMode();
    playedLater();
    quietest();
    sameChannel();
    restarts();
    finds();
    neighbours();
    twoFriends();
    paceBesidePairing();
    doneLost();
    addedWithAGuest();
    storedLate();
    keyKept();
    oneAtATime();
    besideTheSimulator();
    addedAtTheSimulatorsStart();
    afterTheSimulator();
    olderTimer();
    setAside();
    takenAtTheEnd();
    besideAnother();
    onTrial();
    nameAgain();
    nameToTheOther();
    storage();
    guests(0);
    guests(15);
    takenOver(0);
    takenOver(15);
    takenOver(30);
    takeOverUnheard();
    neverMet();
    restartInTheirRound();
    manyUnderFriends();
    onlyOwn(0);
    onlyOwn(15);
    anythingGoes(0);
    anythingGoes(15);
    anythingGoes(30);
    friendsNear(0);
    friendsNear(15);
    notToBeUsed();
    lentByOlder();
    numbersAfterAGuest();
    lapsAndGuests();
    unsentOverAGuest();
    savedLaps(0);
    savedLaps(15);
    channelsThen(0);
    channelsThen(15);
    savedFails();
    savedDates(0);
    savedDates(15);
    savedModes(0);
    savedModes(15);
    savedWhose();
    stoppingFails();
    several();
    halfStored();
    addedBeside();
    followed(0, -2);
    followed(0, 9);
    followed(10, -2);
    followed(10, 9);
    whichFollowed();
    whichTimer();
    roundBeside();
    eachOnesLevels();
    changedOver(2, 0, 9, false, false);
    changedOver(2, 10, 9, false, false);
    changedOver(4, 0, 9, false, false);
    changedOver(4, 10, 9, false, false);
    changedOver(4, 0, -2, false, false);
    changedOver(2, 0, 9, true, false);
    changedOver(4, 0, 9, true, false);
    changedOver(4, 10, 9, true, false);
    changedOver(4, 0, 9, false, true);
    changedWhileAsked();
    changedFor();
    moved(0);
    moved(10);
    moveLost();
    moveCut();
    notMoved();
    whereTo();
    notFromCompany();
    notWhileFlownBeside();
    moveUpdated();
    guestBesideOthers();
    stopThenCancel();
    usedAsFound();
    moveFails();
    moveRefused();
    moveStoredLate();
    moveAndGuest();
    moveAtTheEdge();
    moveBeside(0);
    moveBeside(10);
    moreThanRoom();
    shortOfMemory();
    othersGoOn();
    offAndOn();
    besideAnotherSet();
    overUsb();
    fasterTogether();
    named();
    notInUse(0);
    notInUse(15);
    roles();
    chosenUnheard();   // these last: some of those before have limits that fit their random numbers
    statusBesidePasses();
    printf("test_pairs: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
