// A firmware update end to end: the base station's link and update steps
// (common/base_link.cpp, common/ota_update.cpp) against the timer's real
// end (firmware/src/timer_end.cpp, ota_device.cpp) over a simulated air.
// Each packet goes out on its sender's modulation and is heard only by a
// receiver on the same one; a radio that sends hears nothing; packets can
// be lost. All of it once with any timer and once with a paired one (seal.h). The timer restarts as the platform asks: into update mode, into
// the new image, or back into the old one. The package and the key are the
// test fixtures (firmware/test/fixtures/ota/make_fixtures.py).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "gate_api.h"
#include "self_turn.h"
#include "../../firmware/src/timer_end.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;

static Bytes load(const char* name) {
    std::string path = std::string("../firmware/test/fixtures/ota/") + name;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) {
        printf("missing fixture %s\n", path.c_str());
        exit(1);
    }
    Bytes b;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) b.insert(b.end(), buf, buf + n);
    fclose(f);
    return b;
}

static uint8_t key[ota::kPublicKeyBytes];
static Bytes oldImage, newImage, package;

static uint32_t rnd() {
    static uint32_t x = 2463534242u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return x;
}

// The timer and the base station are a pair.
static bool paired = false;
static seal::Pair thePair() {
    seal::Pair p;
    p.net = 0x4711;
    for (size_t i = 0; i < sizeof p.key; ++i) p.key[i] = (uint8_t)(3 * i + 1);
    return p;
}
constexpr uint32_t kId = 7;
static const Bytes& theRecord() {
    static Bytes b;
    if (b.empty()) {
        pairing::Record r;
        r.pair = thePair();
        r.id = kId;
        r.channel = 2;
        uint8_t out[pairing::kRecordBytes];
        pairing::write(r, out);
        b.assign(out, out + sizeof out);
    }
    return b;
}
struct NoStore : pairing::Store {   // an update stores nothing of a pair
    bool save(pairing::Slot, const uint8_t*, size_t) override { return false; }
    bool saveName(pairing::Slot, const char*) override { return true; }
    bool keep() override { return false; }
    bool move(const uint8_t*, size_t) override { return false; }
    bool erase(pairing::Slot) override { return true; }
};
struct OnePair : base::Pairs::Keep {   // if the test is of a paired set
    size_t load(unsigned place, uint8_t (&out)[base::Pairs::kStored]) override {
        if (place || !paired) return 0;
        memcpy(out, theRecord().data(), theRecord().size());
        return sizeof out;
    }
    bool save(unsigned, const uint8_t*, size_t) override { return true; }
    uint8_t loadUse() override { return 0; }
    bool saveUse(uint8_t) override { return true; }
    void loadOwner(char (&name)[pairing::kOwnerBytes + 1]) override { name[0] = 0; }
    bool saveOwner(const char*) override { return false; }
};
static void random(uint8_t* out, size_t n) {
    while (n--) *out++ = (uint8_t)(rnd() >> 11);
}

static const uint8_t* elfId(const Bytes& image) { return image.data() + 176; }

struct MemStore : base::Store {
    Bytes b;
    uint32_t size() const override { return (uint32_t)b.size(); }
    bool read(uint32_t at, uint8_t* out, size_t n) override {
        if (at + n > b.size()) return false;
        memcpy(out, b.data() + at, n);
        return true;
    }
};

// The timer's flash as the bootloader sees it: two slots, the one that
// starts, and whether the image in it is on trial.
struct Flash : ota::Platform {
    Bytes image = oldImage, slot;   // the running image, the other slot
    bool trial = false, slotOk = false, activated = false;
    uint32_t slotFor = 0;
    Bytes kept;
    bool restartAsked = false, restartUpdate = false;
    bool rollBack = false;   // the new image fails before it answers: the bootloader goes back
    bool racing = false;
    int confirms = 0, updateStarts = 0;
    void running(uint8_t (&id)[ota::kIdBytes], char (&version)[ota::kInfoVersion + 1], bool* onTrial) override {
        memcpy(id, elfId(image), ota::kIdBytes);
        snprintf(version, sizeof version, "%s", id[0] == 0x11 ? "test-1.0" : "test-0.9");
        *onTrial = trial;
    }
    bool readRunning(uint32_t offset, uint8_t* out, size_t n) override {
        if (offset + n > image.size()) return false;
        memcpy(out, image.data() + offset, n);
        return true;
    }
    uint32_t slotSize() override { return 0x1E0000; }
    bool slotBegin(uint32_t size) override {
        slot.clear();
        slotFor = size;
        slotOk = false;
        return true;
    }
    bool slotWrite(const uint8_t* p, size_t n) override {
        if (slot.size() + n > slotFor) return false;
        slot.insert(slot.end(), p, p + n);
        return true;
    }
    bool slotFinish() override { return slotOk = slot.size() == slotFor; }
    void slotAbort() override { slot.clear(); }
    bool slotActivate() override { return activated = slotOk; }
    bool keepManifest(const uint8_t* raw) override {
        kept.assign(raw, raw + ota::kManifestBytes);
        return true;
    }
    void restart(bool updateMode) override {
        restartAsked = true;
        restartUpdate = updateMode;
    }
    void confirm() override {
        ++confirms;
        trial = false;
    }
    ota::Error mayUpdate() override { return racing ? ota::Error::Racing : ota::Error::None; }
};

// The timer as lora.cpp runs it: what it hears goes to its TimerEnd, and its
// radio is on the modulation the Device says. Its worker task, too.
struct Timer : TimerEnd::Rest {
    static constexpr uint32_t kStartMs = 400;   // a restart: no radio this long
    Flash flash;
    uint16_t bootNo;
    std::unique_ptr<gate::Station> station;
    std::unique_ptr<ota::Device> device;
    NoStore store;
    std::unique_ptr<pairing::Keeper> keeper;
    std::unique_ptr<TimerEnd> end;
    gate::State says;
    uint32_t downUntil = 0;
    int boots = 1;

    explicit Timer(uint16_t boot, const Bytes& image = oldImage) : bootNo(boot) {
        flash.image = image;
        start(false, 0);
    }
    bool isBorrowed = false;   // the base station here is not its owner's
    bool isLent = false;       // it is, and somebody else borrows the timer
    void start(bool updateMode, uint32_t now) {
        station.reset(new gate::Station(gate::kDefaultNet, bootNo));
        keeper.reset(new pairing::Keeper(kId, gate::kDefaultNet, random, store));
        const pairing::Keeper::Stored theirs{theRecord().data(), theRecord().size(), "", false}, broken{theRecord().data(), 1, "", false};
        pairing::Record r;
        CHECK(pairing::read(theRecord().data(), theRecord().size(), r));
        r.pair.key[0] ^= 1, r.pair.net ^= 1;   // somebody else's
        uint8_t other[pairing::kRecordBytes];
        pairing::write(r, other);
        const pairing::Keeper::Stored others{other, sizeof other, "", false};
        if (paired) keeper->begin(isBorrowed ? broken : theirs, isBorrowed ? theirs : isLent ? others : pairing::Keeper::Stored());
        device.reset();   // frees the old ring first
        device.reset(new ota::Device(flash, key));
        says = gate::State();
        says.power.source = hw::Source::Poe;
        says.slotsCurrent = true;
        end.reset(new TimerEnd(*station, *keeper, *device, *this));
        if (updateMode && !flash.kept.empty() && device->startUpdate(flash.kept.data(), now)) ++flash.updateStarts;
    }
    // After a reply that asked for it has gone out.
    void reboot(uint32_t now) {
        flash.restartAsked = false;
        bool update = flash.restartUpdate;
        if (!update && flash.activated) {   // the bootloader starts the other slot, on trial
            flash.activated = false;
            if (!flash.rollBack) {
                flash.image = flash.slot;
                flash.trial = true;
            }
        } else if (!update && flash.trial) {
            // A restart before it was kept: back to the old image (boot_policy.h).
            flash.image = oldImage;
            flash.trial = false;
        }
        ++bootNo;
        ++boots;
        downUntil = now + kStartMs;
        start(update, now);
    }
    air::Modulation modulation() const {
        air::Modulation m;
        return device->fast(&m) ? m : air::kModulation;
    }
    size_t answer(const uint8_t* data, size_t n, uint8_t (&out)[sx::kMaxPayload], uint32_t now) {
        says.nowMs = now;
        return end->hears(data, n, out, now).n;
    }
    uint32_t khz(uint32_t now) { return pairing::khz(end->channel(now)); }
    // The rest of the timer.
    bool execute(const gate::Poll&, gate::Refusal&) override { return true; }
    gate::State state() override {
        says.race = round();
        says.ota = device->info();
        return says;
    }
    bool racing() override { return flash.racing; }
    uint8_t round() override { return flash.racing ? gate::kRaceRunning : gate::kRaceStopped; }
    bool raceFrom(uint32_t*) override { return false; }
    bool dark() override { return false; }
};

struct Air {
    static constexpr uint32_t kTurnMs = 8;     // heard to answer: UARTs, the timer's work
    static constexpr uint32_t kModemMs = 6;    // the modem takes a new modulation
    static constexpr uint32_t kUartBytesPerMs = 42;   // the base station's UART to the modem: 420000 baud
    struct Packet {
        uint8_t data[sx::kMaxPayload];
        size_t n = 0;
        uint32_t start = 0, end = 0;
        air::Modulation mod;
        bool on = false, lost = false, fromUpdate = false;
    };
    base::Link link;
    base::Updater updater;
    OnePair keep;
    base::Pairs pairs{link, random, keep};
    base::Crew crew{link, pairs, random};
    Timer& timer;
    uint32_t modemKhz = 0, wantKhz = 0, timerKhz = 0;   // where each radio is
    MemStore store;
    uint32_t now = 1000;
    unsigned lossPct = 0;           // each packet, either way
    bool deafFast = false;          // nothing gets through on a fast modulation
    bool deaf = false;              // nothing gets through at all (the timer's radio is off)
    bool crowded = false;           // the timer hears another set, this end does not: polls come slower
    // The base station writes its own flash: each erase stops its code and
    // its UART's interrupt this long, out of every period.
    uint32_t eraseMs = 0, erasePeriodMs = 0;
    static constexpr size_t kUartFifo = 128;   // what comes in meanwhile and is longer than this is lost
    bool sentOwed = false, sentUpdate = false; // the modem's word on a packet, not read yet
    air::Modulation modem = air::kModulation;
    uint32_t modemAt = 0;
    bool modemSwitching = false;
    Packet down, up;                // base to timer, timer to base
    // Frames on their way to the modem, or waiting in its UART buffer for
    // the packet on the air to end.
    struct Handed {
        Packet p;
        uint32_t readyAt = 0;
    };
    std::deque<Handed> uart;
    uint32_t piecesOnAir = 0;

    explicit Air(Timer& t) : updater(link, key), timer(t) {
        link.setModem("c5-gate-modem 6 (sx1280)");
        pairs.begin(now);
        modemKhz = pairs.khz(false, false, false, now);
        store.b = package;
    }
    uint32_t airMs(const air::Modulation& m, size_t n) const { return air::airtimeUs(m, n) / 1000 + 1; }
    bool modemStuck = false;   // it does not confirm the modulation it is told
    bool lost(const Packet& p) {
        if (p.lost || deaf || (deafFast && !(p.mod == air::kModulation))) return true;
        return lossPct && rnd() % 100 < lossPct;
    }
    void step() {
        timer.says.nowMs = now;
        bool timerUp = now >= timer.downUntil;
        // The timer's radio follows between its packets, the modem likewise.
        if (!up.on) timerKhz = timer.khz(now);
        if (crowded && now % 1000 == 0) {
            const uint8_t theirs[] = {lorapkt::kMagic, seal::kVersion, lorapkt::kTypeGatePoll, 0x12, 0x34, 4, 1, 2, 3, 4};
            timer.station->overhear(theirs, sizeof theirs, now);
        }
        base::Gate{link, updater, pairs, crew}.follow(false, now);
        if (!modemSwitching && !down.on && uart.empty() && !sentOwed) wantKhz = pairs.khz(!(updater.modemWanted() == air::kModulation), updater.away(now), updater.moving(now), now);
        if ((!(updater.modemWanted() == modem) || wantKhz != modemKhz) && !modemSwitching && !down.on && uart.empty()) {
            modemSwitching = true;
            modemAt = now + kModemMs;
        }
        if (modemSwitching && now >= modemAt && !modemStuck) {
            modemSwitching = false;
            modem = updater.modemWanted();
            modemKhz = wantKhz;
            updater.modemConfigured(modem);
        }
        if (down.on && now >= down.end) {
            down.on = false;
            sentOwed = true;
            sentUpdate = down.fromUpdate;
            if (timerUp && !up.on && down.mod == timer.modulation() && modemKhz == timerKhz && !lost(down)) {
                size_t m = timer.answer(down.data, down.n, up.data, now);
                if (m) {
                    up.n = m;
                    up.mod = down.mod;   // on the modulation it was heard on, before a switch
                    up.start = now + kTurnMs;
                    up.end = up.start + airMs(up.mod, m);
                    up.on = true;
                    up.lost = false;
                }
            }
        }
        bool erasing = eraseMs && now % erasePeriodMs < eraseMs;
        if (sentOwed && !erasing) {
            sentOwed = false;
            if (sentUpdate) updater.sendDone(true, now);
            else link.sendDone(true, now);
        }
        if (up.on && now >= up.end && erasing && up.n + 10 > kUartFifo) up.lost = true;
        if (up.on && now >= up.end && !erasing) {
            up.on = false;
            if (up.mod == modem && modemKhz == timerKhz && !modemSwitching && !lost(up)) {
                if (!updater.received(up.data, up.n, now)) link.received(up.data, up.n, -70, 9.5f, now);
            }
        }
        if (timer.flash.restartAsked && !up.on) timer.reboot(now);
        if (timerUp) {
            timer.device->tick(now);
            for (int i = 0; i < 2; ++i) timer.device->work();   // the worker task
        }
        if (erasing) {
            ++now;
            return;
        }
        updater.tick(now);
        // The base station hands the modem a frame: the update's while only
        // its own are in flight (the updater keeps to one), the link's when
        // nothing is (station/src/main.cpp).
        bool linkInFlight = (down.on && !down.fromUpdate) || (!uart.empty() && !uart.front().p.fromUpdate);
        bool anyInFlight = down.on || !uart.empty();
        if (!modemSwitching && !linkInFlight) {
            Handed h;
            size_t n = updater.poll(now, h.p.data, sizeof h.p.data);
            h.p.fromUpdate = n > 0;
            if (n) {
                if (h.p.data[2] == lorapkt::kTypeOtaData) ++piecesOnAir;
            } else if (!anyInFlight) {
                n = link.poll(now, h.p.data, sizeof h.p.data);
            }
            if (n) {
                h.p.n = n;
                uint32_t from = uart.empty() ? now : uart.back().readyAt;
                h.readyAt = from + (uint32_t)(n + 6 + kUartBytesPerMs - 1) / kUartBytesPerMs;
                uart.push_back(h);
            }
        }
        // The modem sends the next frame it has once the radio is free.
        if (!down.on && !modemSwitching && !uart.empty() && uart.front().readyAt <= now) {
            down = uart.front().p;
            uart.pop_front();
            down.mod = modem;
            down.start = now;
            down.end = now + airMs(modem, down.n);
            down.on = true;
            down.lost = up.on;   // the timer is sending: neither hears the other
            if (up.on) up.lost = true;
        }
        ++now;
    }
    void run(uint32_t ms) {
        for (uint32_t end = now + ms; now < end;) step();
    }
    // Until the update ends, at most ms.
    void runUpdate(uint32_t ms) {
        for (uint32_t end = now + ms; now < end && updater.active();) step();
    }
    std::string api(const char* method, const char* form, const char* path = "/api/ota") {
        char out[8192];
        size_t len;
        std::string whole = form;   // as the page: for the timer it means
        char id[20];
        if (link.timerId()) snprintf(id, sizeof id, "%stimer=%08lX", whole.empty() ? "" : "&", (unsigned long)link.timerId()), whole += id;
        base::Gate{link, updater, pairs, crew}.api(method, path, whole.c_str(), false, false, now, out, sizeof out, &len);
        return std::string(out, len);
    }
};

static bool has(const std::string& s, const char* part) {
    bool ok = s.find(part) != std::string::npos;
    if (!ok) printf("  missing %s in %s\n", part, s.c_str());
    return ok;
}

// The number after "key": in s, or -1.
static long number(const std::string& s, const char* key) {
    std::string k = std::string("\"") + key + "\":";
    size_t at = s.find(k);
    return at == std::string::npos ? -1 : strtol(s.c_str() + at + k.size(), nullptr, 10);
}

static void loadAndStart(Air& a) {
    const char* why = nullptr;
    CHECK(a.updater.load(&a.store, &why));
    // The link finds the timer (it searches once a second or so), then the
    // seats are read.
    for (uint32_t end = a.now + 20000; a.now < end && !a.link.linkUp(a.now);) a.step();
    a.run(2000);
    CHECK(a.link.linkUp(a.now));
    CHECK(a.updater.start(a.now, &why));
}

static void testDeltaUpdate(unsigned loss) {
    Timer t(100);
    Air a(t);
    a.lossPct = loss;
    if (!loss) {   // what the timer runs is asked once the link is up, before the page asks; a lost ask is asked again
        const char* why = nullptr;
        CHECK(a.updater.load(&a.store, &why));
        for (uint32_t end = a.now + 20000; a.now < end && !a.link.linkUp(a.now);) a.step();
        std::string s = a.api("GET", "");
        a.deaf = true;   // longer than the link keeps a command
        a.run(6000);
        s = a.api("GET", "");
        CHECK(has(s, "\"timer\":null") && has(s, "\"step\":\"idle\""));
        a.deaf = false;
        for (uint32_t end = a.now + 20000; a.now < end && !a.link.linkUp(a.now);) a.step();
        a.run(3000);
        s = a.api("GET", "");
        CHECK(has(s, "\"version\":\"test-0.9\",\"update_mode\":false") && has(s, "\"id\":\"0102030405060708\""));
        CHECK(has(s, "{\"kind\":\"delta\",\"from\":\"0102030405060708\",\"bytes\":142}"));
    }
    loadAndStart(a);
    a.runUpdate(400000);
    if (a.updater.error()) printf("  error: %s\n", a.updater.error());
    CHECK(a.updater.step() == base::Updater::Step::Done);
    CHECK(t.flash.image == newImage && !t.flash.trial && t.flash.confirms == 1 && t.flash.updateStarts == 1);
    CHECK(a.updater.sending() && a.updater.sending()->kind == ota::Kind::Delta);
    CHECK(a.updater.fallbacks() == 0 || loss > 0);
    // The link is the link's again.
    CHECK(a.updater.modemWanted() == air::kModulation && a.modem == air::kModulation && !a.link.paused());
    a.run(3000);
    // On a poor link any one moment may be a silent one.
    for (uint32_t end = a.now + (loss ? 10000 : 0); a.now < end && !a.link.linkUp(a.now);) a.step();
    CHECK(a.link.linkUp(a.now) && a.link.boot() == t.bootNo);
    std::string s = a.api("GET", "");
    CHECK(has(s, "\"step\":\"done\"") && has(s, "\"error\":null") && has(s, "\"part\":\"delta\""));
    CHECK(has(s, "{\"name\":\"confirm\",\"state\":\"done\"}") && has(s, "\"version\":\"test-1.0\""));
    CHECK(has(s, "new image kept: update done"));
}

// The timer runs an image the package has no delta from: the whole image.
static void testFullUpdate() {
    Bytes other = oldImage;
    other[176] = 0x42;   // another ELF id
    Timer t(200, other);
    Air a(t);
    a.lossPct = 10;
    loadAndStart(a);
    // While it sends: the page sees progress and the fast modulation.
    for (uint32_t end = a.now + 200000; a.now < end && a.updater.step() != base::Updater::Step::Send;) a.step();
    a.run(200);
    std::string s = a.api("GET", "");
    CHECK(has(s, "\"step\":\"send\"") && has(s, "\"part\":\"full\"") && has(s, "\"sf\":6,\"bw_khz\":1625"));
    CHECK(has(s, "{\"name\":\"prepare\",\"state\":\"done\"},{\"name\":\"fast\",\"state\":\"done\"},{\"name\":\"send\",\"state\":\"active\"}"));
    a.runUpdate(400000);
    if (a.updater.error()) printf("  error: %s\n", a.updater.error());
    CHECK(a.updater.step() == base::Updater::Step::Done && t.flash.image == newImage);
    CHECK(a.updater.sending()->kind == ota::Kind::Full && a.updater.acked() == a.updater.sending()->payloadSize);
    // The timer's own count: the air here only loses whole packets, and each
    // lost piece was sent again.
    s = a.api("GET", "");
    CHECK(has(s, "timer: ") && number(s, "bad_crc") == 0 && number(s, "again") > 0);
    CHECK(number(s, "lost") == number(s, "again") && number(s, "heard") + number(s, "lost") <= number(s, "pieces"));
}

// With nothing lost, a piece takes its time on the air plus the UART's
// 6 ms to the modem: one frame at a time, as on the hardware (26 ms).
static void testPiecePace() {
    Bytes other = oldImage;
    other[176] = 0x42;
    Timer t(250, other);
    Air a(t);
    loadAndStart(a);
    for (uint32_t end = a.now + 200000; a.now < end && a.updater.step() != base::Updater::Step::Send;) a.step();
    uint32_t start = a.now;   // the first piece went out in this step
    for (uint32_t end = a.now + 200000; a.now < end && a.updater.step() == base::Updater::Step::Send;) a.step();
    uint32_t pieces = a.piecesOnAir, ms = a.now - start;
    uint32_t airMs = air::airtimeUs(base::Updater::kFastModes[0], lorapkt::kHeader + ota::kDataHeader + ota::kPieceBytes) / 1000;
    printf("  %u pieces in %u ms: %.1f ms each, %u ms on the air\n", (unsigned)pieces, (unsigned)ms,
           (double)ms / pieces, (unsigned)airMs);
    CHECK(pieces == ota::pieces(a.updater.sending()->payloadSize));   // none again
    CHECK(ms > pieces * (airMs + 5) && ms < pieces * (airMs + 10));
    a.runUpdate(400000);
    CHECK(a.updater.step() == base::Updater::Step::Done && t.flash.image == newImage);
}

// The fast link dies halfway: back to the link's modulation, then fast
// again where it left off.
static void testFastDropsMidway() {
    Bytes other = oldImage;
    other[176] = 0x43;   // the whole image: enough pieces to drop in the middle
    Timer t(300, other);
    Air a(t);
    loadAndStart(a);
    for (uint32_t end = a.now + 200000; a.now < end && a.updater.acked() < 4000;) a.step();
    CHECK(a.updater.step() == base::Updater::Step::Send);
    uint32_t before = a.updater.acked();
    a.deafFast = true;
    a.run(base::Updater::kFallbackMs + 200);
    CHECK(a.updater.fallbacks() == 1 && a.updater.modemWanted() == air::kModulation);
    a.deafFast = false;
    a.runUpdate(400000);
    if (a.updater.error()) printf("  error: %s\n", a.updater.error());
    CHECK(a.updater.step() == base::Updater::Step::Done && t.flash.image == newImage);
    // It went on from where it was, not from the start.
    CHECK(a.piecesOnAir < 2 * ota::pieces(a.updater.sending()->payloadSize) && before >= 4000);
}

// No fast link at all: each fast modulation tried, then the update ends,
// the timer leaves update mode and the link works as before.
static void testNoFastLink() {
    Timer t(400);
    Air a(t);
    a.deafFast = true;
    loadAndStart(a);
    a.runUpdate(400000);
    CHECK(a.updater.step() == base::Updater::Step::Failed);
    CHECK(a.updater.error() && strstr(a.updater.error(), "closer"));
    a.run(5000);
    std::string s = a.api("GET", "");
    CHECK(has(s, "\"resumable\":true") && t.device->updateMode());
    a.run(base::Updater::kHoldMs);   // nobody starts it again
    CHECK(!t.device->updateMode() && t.flash.image == oldImage && a.link.linkUp(a.now) && !a.link.paused());
    CHECK(a.modem == air::kModulation);
    s = a.api("GET", "");
    CHECK(has(s, "\"resumable\":false"));
    CHECK(has(s, "\"step\":\"failed\"") && has(s, "{\"name\":\"fast\",\"state\":\"failed\"}"));
}

// The timer's radio goes off for a minute in the middle: the update fails
// with the link down, so its abort expires unheard. Once the timer is heard
// again it is told again and leaves update mode, well before its own
// kIdleMs; the update can then start over.
static void testTimerSilentMidway() {
    Bytes other = oldImage;
    other[176] = 0x45;
    Timer t(1100, other);
    Air a(t);
    loadAndStart(a);
    for (uint32_t end = a.now + 200000; a.now < end && a.updater.acked() < 2000;) a.step();
    CHECK(a.updater.step() == base::Updater::Step::Send);
    a.deaf = true;
    a.run(60000);
    CHECK(a.updater.step() == base::Updater::Step::Failed && t.device->updateMode());
    a.run(base::Updater::kHoldMs);
    a.deaf = false;
    a.run(15000);
    CHECK(!t.device->updateMode() && a.link.linkUp(a.now) && t.flash.image[176] == 0x45);
    std::string r = a.api("POST", "action=start");
    CHECK(has(r, "\"ok\":true"));
    a.runUpdate(400000);
    CHECK(a.updater.step() == base::Updater::Step::Done && t.flash.image == newImage);
}

// The base station stalls a while (writing a package to flash) and polls
// nothing: a start right after still goes, but not with the timer gone.
static void testStartAfterStall() {
    Timer t(1200);
    Air a(t);
    const char* why = nullptr;
    CHECK(a.updater.load(&a.store, &why));
    for (uint32_t end = a.now + 20000; a.now < end && !a.link.linkUp(a.now);) a.step();
    a.run(2000);
    a.now += 12000;
    CHECK(!a.link.linkUp(a.now));
    CHECK(a.updater.start(a.now, &why));
    a.runUpdate(400000);
    CHECK(a.updater.step() == base::Updater::Step::Done && t.flash.image == newImage);

    Timer t2(1300);
    Air b(t2);
    CHECK(b.updater.load(&b.store, &why));
    for (uint32_t end = b.now + 20000; b.now < end && !b.link.linkUp(b.now);) b.step();
    b.deaf = true;   // the timer went: a start soon after fails in its check, later it is refused
    b.run(5000);
    CHECK(b.updater.start(b.now, &why));
    b.run(15000);
    CHECK(b.updater.step() == base::Updater::Step::Failed && strstr(b.updater.error(), "no link"));
    b.run(30000);
    CHECK(!b.updater.start(b.now, &why) && strstr(why, "no link"));
    CHECK(t2.boots == 1);
}

// The new image never answers: the bootloader goes back to the old one.
static void testRolledBack() {
    Timer t(500);
    t.flash.rollBack = true;
    Air a(t);
    loadAndStart(a);
    a.runUpdate(400000);
    CHECK(a.updater.step() == base::Updater::Step::Failed);
    CHECK(a.updater.error() && strstr(a.updater.error(), "old image"));
    CHECK(t.flash.image == oldImage);
}

static void testRefusals() {
    // A race runs: refused before anything starts.
    {
        Timer t(600);
        t.flash.racing = true;
        Air a(t);
        loadAndStart(a);
        a.runUpdate(60000);
        CHECK(a.updater.step() == base::Updater::Step::Failed && strstr(a.updater.error(), "race"));
        CHECK(t.boots == 1 && t.flash.kept.empty());
    }
    // Borrowed: only its owner's base station updates it.
    if (paired) {
        Timer t(620);
        t.isBorrowed = true;
        t.start(false, 0);
        Air a(t);
        const char* why = nullptr;
        CHECK(a.updater.load(&a.store, &why));
        for (uint32_t end = a.now + 20000; a.now < end && !a.link.linkUp(a.now);) a.step();
        CHECK(a.link.linkUp(a.now) && a.link.borrowed() && !a.updater.start(a.now, &why) && strstr(why, "borrowed"));
        for (uint32_t end = a.now + 5000; a.now < end;) a.step();
        CHECK(a.link.otaKnown() && !a.updater.active());   // what it runs is known all the same
    }
    // Lent to somebody: said, and not that there is no link.
    if (paired) {
        Timer t(630);
        t.isLent = true;
        t.start(false, 0);
        Air a(t);
        const char* why = nullptr;
        CHECK(a.updater.load(&a.store, &why));
        for (uint32_t end = a.now + 120000; a.now < end && !a.link.lent().on;) a.step();
        CHECK(a.link.lent().on && !a.updater.start(a.now, &why) && strstr(why, "lent"));
    }
    // LiveTime runs a race at this base station: refused with that reason.
    {
        Timer t(650);
        Air a(t);
        a.link.setLapRF(true, 1);
        loadAndStart(a);
        a.runUpdate(60000);
        CHECK(a.updater.step() == base::Updater::Step::Failed && strstr(a.updater.error(), "LiveTime"));
        CHECK(t.boots == 1 && t.flash.kept.empty());
    }
    // The timer already runs the package's image.
    {
        Timer t(700, newImage);
        Air a(t);
        loadAndStart(a);
        a.runUpdate(60000);
        CHECK(a.updater.step() == base::Updater::Step::Failed && strstr(a.updater.error(), "already"));
        CHECK(t.boots == 1);
    }
    // A package damaged or signed with another key does not load.
    {
        Timer t(800);
        Air a(t);
        const char* why = nullptr;
        a.store.b[8 + 20] ^= 1;   // a signed byte of the first manifest
        CHECK(!a.updater.load(&a.store, &why) && strstr(why, "signed"));
        a.store.b = package;
        a.store.b.pop_back();
        CHECK(!a.updater.load(&a.store, &why) && strstr(why, "damaged"));
        a.store.b = Bytes(package.begin(), package.begin() + 6);
        CHECK(!a.updater.load(&a.store, &why));
        CHECK(!a.updater.start(a.now, &why) && strstr(why, "no package"));
    }
    // A modem that cannot carry whole pieces.
    {
        Timer t(900);
        Air a(t);
        a.link.setModem("c5-gate-modem 5 (sx1280)");
        const char* why = nullptr;
        CHECK(a.updater.load(&a.store, &why));
        a.run(3000);
        CHECK(!a.updater.start(a.now, &why) && strstr(why, "modem"));
    }
}

// Cancelled while it sends: the timer leaves update mode, keeps its image.
static void testCancel() {
    Bytes other = oldImage;
    other[176] = 0x44;
    Timer t(1000, other);
    Air a(t);
    loadAndStart(a);
    for (uint32_t end = a.now + 200000; a.now < end && a.updater.acked() < 2000;) a.step();
    std::string r = a.api("POST", "action=cancel");
    CHECK(has(r, "\"ok\":true") && a.updater.step() == base::Updater::Step::Failed);
    a.run(8000);
    CHECK(!t.device->updateMode() && a.link.linkUp(a.now) && t.flash.image[176] == 0x44);
    // And it can start again.
    r = a.api("POST", "action=start");
    CHECK(has(r, "\"ok\":true"));
    a.runUpdate(400000);
    CHECK(a.updater.step() == base::Updater::Step::Done && t.flash.image == newImage);
}

// Stopped in its last step, the new image on trial: nothing would keep it,
// and the page would show "on trial" until a restart threw it away. Once it
// has answered a while, the base station keeps it as the confirm step would.
static void testKeptAfterStop() {
    Timer t(1400);
    Air a(t);
    loadAndStart(a);
    for (uint32_t end = a.now + 400000; a.now < end && a.updater.step() != base::Updater::Step::Confirm;) a.step();
    CHECK(a.updater.step() == base::Updater::Step::Confirm && t.flash.trial);
    std::string r = a.api("POST", "action=cancel");
    CHECK(has(r, "\"ok\":true") && a.updater.step() == base::Updater::Step::Failed);
    a.run(40000);
    CHECK(t.flash.image == newImage && !t.flash.trial && t.flash.confirms == 1);
    std::string s = a.api("GET", "");
    CHECK(has(s, "\"on_trial\":false"));
}

// The log survives a restart of the base station: its lines go to text and
// back, with a line saying so, and restoring is not a new line to save.
static void testLogKept() {
    Timer t(1500);
    Air a(t);
    loadAndStart(a);
    a.run(3000);
    a.api("POST", "action=cancel");
    CHECK(a.updater.logSerial() > 0);
    char text[base::Updater::kLogText];
    size_t n = a.updater.logText(text, sizeof text);
    CHECK(n && n == strlen(text) && has(text, "failed: cancelled"));
    base::Link link;
    base::Updater after(link, key);
    after.restoreLog(text);
    CHECK(after.logSerial() == 0);
    char again[base::Updater::kLogText];
    after.logText(again, sizeof again);
    CHECK(std::string(again) == std::string(text) + "(the base station restarted)\n");
    after.restoreLog("");
    CHECK(after.logText(again, sizeof again) == 0);
}

using Step = base::Updater::Step;

static Bytes otherImage(uint8_t id) {   // one the package has no delta from: the whole image is sent
    Bytes other = oldImage;
    other[176] = id;
    return other;
}

static void toStep(Air& a, Step s) {
    for (uint32_t end = a.now + 400000; a.now < end && a.updater.active() && a.updater.step() != s;) a.step();
    CHECK(a.updater.step() == s);
}

static bool finishes(Air& a, const char* what, const char* when, unsigned ms) {
    a.runUpdate(400000);
    bool ok = a.updater.step() == Step::Done && a.timer.flash.image == newImage;
    if (!ok) printf("  %s, %s, %u ms: %s\n", what, when, ms, a.updater.error() ? a.updater.error() : "not done");
    return ok;
}

// Nothing gets through for longer than the link keeps a command, or the base
// station's loop is held that long, in any step: the step's command is asked
// again and the update goes on. Each step has its own, longer, deadline.
static void testGapInAnyStep() {
    for (Step s : {Step::Restart, Step::Prepare, Step::Fast, Step::Send, Step::Verify, Step::Reboot, Step::Confirm})
        for (uint32_t ms : {3000u, 5500u, 8000u, 12000u}) {
            Timer t(1600, otherImage(0x46));
            Air a(t);
            loadAndStart(a);
            toStep(a, s);
            a.deaf = true;
            a.run(ms);
            a.deaf = false;
            CHECK(finishes(a, "gap", base::stepName(s), ms));
            Timer t2(1700, otherImage(0x46));
            Air b(t2);
            loadAndStart(b);
            toStep(b, s);
            b.updater.tick(b.now);   // its command is queued
            b.now += ms;
            CHECK(finishes(b, "loop held", base::stepName(s), ms));
        }
}

// The timer has every piece, and its last acks are lost until it has gone
// back to the link's modulation: the update goes on to the check, however
// far the timer has come with it.
static void testLastAckLost() {
    for (uint32_t ms : {500u, 1200u, 2000u, 4000u}) {
        Timer t(1800, otherImage(0x47));
        Air a(t);
        loadAndStart(a);
        toStep(a, Step::Send);
        uint32_t total = ota::pieces(a.updater.sending()->payloadSize);
        for (uint32_t end = a.now + 400000; a.now < end && t.device->ack(0, 0).next != total;) a.step();
        a.deaf = true;
        a.run(ms);
        a.deaf = false;
        CHECK(finishes(a, "last ack lost", "send", ms));
        CHECK(a.updater.acked() == a.updater.sending()->payloadSize);
    }
}

// The timer has gone into update mode, on everybody's channel, and the reply
// that said so is lost: the silence after it is enough to look there.
static void testRestartAnswerLost() {
    Timer t(1850, otherImage(0x4A));
    Air a(t);
    loadAndStart(a);
    toStep(a, Step::Restart);
    for (uint32_t end = a.now + 10000; a.now < end && t.boots == 1; a.step())
        if (t.flash.restartAsked && a.up.on) a.up.lost = true;
    CHECK(t.boots == 2);
    uint32_t from = a.now;
    toStep(a, Step::Prepare);
    printf("  paired %d, the answer to the restart lost: found again in %lu ms\n", paired, (unsigned long)(a.now - from));
    CHECK(a.now - from < 7000);   // three lost polls, then a hello on the other channel
    CHECK(finishes(a, "answer lost", "restart", 0));
}

// The timer restarts by itself during the update (it then starts its old
// image, out of update mode): said as such, soon, not as a range problem.
static void testTimerRestarts() {
    for (Step s : {Step::Prepare, Step::Fast, Step::Send, Step::Verify}) {
        Timer t(1900, otherImage(0x48));
        Air a(t);
        loadAndStart(a);
        toStep(a, s);
        a.run(20);
        t.flash.restartUpdate = false;
        t.reboot(a.now);
        uint32_t from = a.now;
        a.runUpdate(400000);
        bool ok = a.updater.step() == Step::Failed && strstr(a.updater.error(), "restarted during the update");
        if (!ok) printf("  restart in %s: %s\n", base::stepName(s), a.updater.error() ? a.updater.error() : "no error");
        CHECK(ok);
        CHECK(a.now - from < 10000);
        a.run(5000);
        CHECK(a.link.linkUp(a.now) && !a.link.paused() && t.flash.image[176] == 0x48);
    }
}

// The timer restarts by itself in the first moments of an update, when the
// order to begin may be under way: the update goes on, and if it does not the
// timer is not sent into update mode afterwards.
static void testRestartsAtBegin() {
    unsigned done = 0, n = 0;
    uint32_t longest = 0;
    for (Step s : {Step::Check, Step::Restart})
        for (uint32_t after = 0; after <= 600; after += 20) {
            Timer t((uint16_t)(3000 + after), otherImage(0x4B));
            Air a(t);
            loadAndStart(a);
            if (s == Step::Restart) toStep(a, s);
            a.run(after);
            if (t.boots != 1) continue;   // told to already
            t.flash.restartUpdate = false;
            t.reboot(a.now);
            a.runUpdate(400000);
            ++n;
            if (a.updater.step() == Step::Done) {
                ++done;
                continue;
            }
            const uint32_t from = a.now;
            uint32_t since = 0;
            for (uint32_t end = a.now + 180000; a.now < end; a.step()) {
                if (t.device->updateMode()) since = a.now;
            }
            if (since && since - from > longest) longest = since - from;
            printf("  %s + %lu ms: %s; in update mode until %ld ms after that\n", base::stepName(s), (unsigned long)after, a.updater.error(), since ? (long)(since - from) : 0L);
            CHECK(!since);
        }
    printf("  paired %d, the timer restarts as an update begins: %u of %u done, in update mode for nothing at most %lu ms\n", paired, done, n, (unsigned long)longest);
}

// The link is gone for long in the middle: the update fails, and a start
// again, also with the same package uploaded anew, goes on with the pieces
// the timer still lacks. Another package starts from the beginning.
static void testGoesOn() {
    for (Step s : {Step::Prepare, Step::Fast, Step::Send, Step::Verify})
        for (bool upload : {false, true}) {
            Timer t(2100, otherImage(0x49));
            Air a(t);
            loadAndStart(a);
            toStep(a, s);
            if (s == Step::Send)
                for (uint32_t end = a.now + 200000; a.now < end && a.updater.acked() < 2000;) a.step();
            uint32_t had = a.updater.acked();
            a.deaf = true;
            a.runUpdate(120000);
            CHECK(a.updater.step() == Step::Failed && t.device->updateMode());
            a.deaf = false;
            a.run(8000);
            const char* why = nullptr;
            if (upload) {
                a.updater.unload();
                a.now += 12000;
                CHECK(a.updater.load(&a.store, &why));
                a.run(3000);
            }
            char out[256];
            size_t len;
            CHECK(a.link.api("POST", "/api/cmd", "cmd=stop", a.now, out, sizeof out, &len) == 400);
            CHECK(has(a.api("POST", "action=start"), "\"ok\":true"));
            a.run(3000);
            CHECK(a.updater.acked() >= had);
            CHECK(finishes(a, "gone on", base::stepName(s), 0));
            CHECK(t.flash.updateStarts == 1 && t.boots == 3);
        }
    Timer t(2200, otherImage(0x4A));
    Air a(t);
    loadAndStart(a);
    toStep(a, Step::Send);
    a.deaf = true;
    a.runUpdate(120000);
    a.deaf = false;
    a.run(5000);
    CHECK(has(a.api("POST", "action=cancel"), "\"ok\":true"));   // instead of waiting it out
    a.run(5000);
    CHECK(!t.device->updateMode() && has(a.api("GET", ""), "\"resumable\":false"));
    CHECK(has(a.api("POST", "action=start"), "\"ok\":true"));
    CHECK(finishes(a, "after a cancel", "send", 0) && t.flash.updateStarts == 2);
}

// A timer that waits in update mode for a start again times nothing: a race
// ends the wait, and an update does not go on in one.
static void testHoldEndsForRace() {
    for (bool start : {false, true}) {
        Timer t(2100, otherImage(0x49));
        Air a(t);
        loadAndStart(a);
        toStep(a, Step::Send);
        a.deaf = true;
        a.runUpdate(120000);
        a.deaf = false;
        a.run(5000);
        CHECK(a.updater.step() == Step::Failed && t.device->updateMode());
        a.link.setLapRF(true, 2);
        if (start) CHECK(has(a.api("POST", "action=start"), "LiveTime runs a race"));
        a.run(5000);
        CHECK(!t.device->updateMode() && !a.updater.active() && has(a.api("GET", ""), "\"resumable\":false"));
        a.link.setLapRF(true, 0);
        CHECK(has(a.api("POST", "action=start"), "\"ok\":true"));
        CHECK(finishes(a, "after a race", "send", 0));
    }
}

// The modem restarts with an update's packet handed over, and says nothing
// of it: the update goes on.
static void testModemRestartsInFast() {
    for (Step s : {Step::Fast, Step::Send}) {
        Timer t(2300, otherImage(0x49));
        Air a(t);
        loadAndStart(a);
        toStep(a, s);
        for (uint32_t end = a.now + 60000; a.now < end && !(a.down.on && a.down.fromUpdate);) a.step();
        CHECK(a.down.on);
        a.down.on = false;
        CHECK(finishes(a, "modem restarted", base::stepName(s), 0));
    }
}

// The base station restarts during an update: the timer is told to leave
// update mode as soon as it is heard, and a start right away waits for that.
static void testStationRestarts() {
    for (bool startAtOnce : {false, true}) {
        Timer t(2300, otherImage(0x4B));
        Air a(t);
        loadAndStart(a);
        toStep(a, Step::Send);
        a.run(300);
        Air b(t);
        b.now = a.now + 3000;
        const char* why = nullptr;
        CHECK(b.updater.load(&b.store, &why));
        for (uint32_t end = b.now + 20000; b.now < end && !b.link.linkUp(b.now);) b.step();
        if (startAtOnce) {
            CHECK(b.updater.start(b.now, &why));
        } else {
            b.run(8000);
            CHECK(!t.device->updateMode() && t.boots == 3);
            CHECK(has(b.api("GET", ""), "told to leave it"));
            CHECK(b.updater.start(b.now, &why));
        }
        CHECK(finishes(b, "station restarted", "send", 0));
    }
}

// While the update runs the timer times nothing: the page's commands are
// refused, and taken again once it has ended.
static void testCommandsRefusedDuringUpdate() {
    Timer t(2000);
    Air a(t);
    loadAndStart(a);
    auto start = [&a]() {
        char out[256];
        size_t len;
        int status = a.link.api("POST", "/api/cmd", "cmd=start&delay=2000", a.now, out, sizeof out, &len);
        return status == 200 ? std::string() : std::string(out, len);
    };
    for (Step s : {Step::Prepare, Step::Send, Step::Confirm}) {
        toStep(a, s);
        CHECK(has(start(), "firmware is being updated"));
    }
    a.runUpdate(400000);
    CHECK(a.updater.step() == Step::Done);
    CHECK(start().empty());
}

// The page may send only the part the timer needs, cut out of the published
// package: each part has its own signature. One for another image is no use.
static void testOnePartPackage() {
    auto part = [](unsigned want) {
        size_t at = 8;
        for (unsigned k = 0;; ++k) {
            ota::Manifest m;
            CHECK(ota::decode(package.data() + at, ota::kManifestBytes, m));
            size_t n = ota::kManifestBytes + m.payloadSize;
            if (k == want) {
                Bytes b = {'C', '5', 'U', 'P', 1, 1, 0, 0};
                b.insert(b.end(), package.begin() + at, package.begin() + at + n);
                return b;
            }
            at += n;
        }
    };
    for (unsigned k : {0u, 1u}) {   // the whole image, the changes
        Timer t(3300);
        Air a(t);
        a.store.b = part(k);
        loadAndStart(a);
        a.runUpdate(400000);
        CHECK(a.updater.step() == Step::Done && t.flash.image == newImage && !t.flash.trial);
        CHECK(a.updater.sending()->kind == (k ? ota::Kind::Delta : ota::Kind::Full));
    }
    Timer t(3400, otherImage(0x51));
    Air a(t);
    a.store.b = part(1);
    loadAndStart(a);
    a.runUpdate(400000);
    CHECK(a.updater.step() == Step::Failed && strstr(a.updater.error(), "no part for the image") && t.boots == 1);
    a.store.b[8 + 40] ^= 1;
    const char* why = nullptr;
    CHECK(!a.updater.load(&a.store, &why));
}

// Nothing is changed about a pair during an update, nor while the timer may
// still be in update mode, where it could not forget it. One that is off says
// so no more, and that ends after the time it would have left by itself.
static void testPairsWait() {
    Timer t(3500, otherImage(0x52));
    Air a(t);
    loadAndStart(a);
    toStep(a, Step::Send);
    CHECK(has(a.api("POST", "do=find", "/api/pair"), "an update is running"));
    a.deaf = true;   // off for good
    a.runUpdate(120000);
    CHECK(a.updater.step() == Step::Failed);
    a.run(1000);
    CHECK(has(a.api("POST", "do=find", "/api/pair"), "still in update mode"));
    a.run(ota::Device::kIdleMs);
    CHECK(has(a.api("POST", "do=find", "/api/pair"), "\"ok\":true") && a.pairs.active());
    CHECK(has(a.api("POST", "action=start"), "a timer is being paired"));
    // The pieces of a whole image take longer than that, and the link itself
    // hears nothing meanwhile: it counts from the update's end.
    Timer t2(3550, otherImage(0x54));
    Air b(t2);
    loadAndStart(b);
    toStep(b, Step::Send);
    b.deaf = true;
    b.now += ota::Device::kIdleMs + 10000;
    b.runUpdate(120000);
    CHECK(b.updater.step() == Step::Failed && has(b.api("POST", "do=find", "/api/pair"), "still in update mode"));
}

// An answer that comes later than the state is asked for again is used.
static void testCrowded() {
    for (unsigned loss : {0u, 10u}) {
        Timer t(3650, loss ? oldImage : otherImage(0x57));
        Air a(t);
        a.lossPct = loss;
        a.crowded = true;
        a.run(10000);
        loadAndStart(a);
        CHECK(finishes(a, "beside another set", "loss", loss));
    }
}

// A base station with a pair updates a timer that has none: the pair waits
// until that is done, however long it takes, and is in use again then. So it is
// after a start of the base station at any step, and when the update fails.
static void testPairAside() {
    static const char kWaits[] = "\"aside\":{\"id\":", kPaired[] = "\"state\":\"paired\"", kNone[] = "\"aside\":null}";
    const bool was = paired;
    const auto withPair = [](Timer& t, uint32_t now) {   // the pair is at this end only
        paired = true;
        std::unique_ptr<Air> a(new Air(t));
        paired = false;
        a->now = now;
        a->link.setRun(rnd() | 1);
        return a;
    };
    const auto startIt = [](Air& a) {
        CHECK(has(a.api("POST", "do=aside", "/api/pair"), "\"ok\":true"));
        loadAndStart(a);
    };
    paired = false;
    {
        Timer t(3700, otherImage(0x55));   // the whole image
        std::unique_ptr<Air> a = withPair(t, 1000);
        a->run(20000);
        CHECK(!a->link.linkUp(a->now) && has(a->api("GET", "", "/api/pair"), kPaired));
        startIt(*a);
        toStep(*a, Step::Send);
        CHECK(has(a->api("GET", "", "/api/pair"), kWaits));
        for (const char* f : {"do=aside", "do=use&id=00000007", "do=find"}) CHECK(has(a->api("POST", f, "/api/pair"), "an update is running"));
        a->pairs.updating(true, false, a->now + 20 * 60000);   // it is slow
        a->pairs.updating(true, false, a->now);
        CHECK(has(a->api("GET", "", "/api/pair"), kWaits));
        CHECK(finishes(*a, "with a pair aside", "send", 0));
        a->run(20);
        CHECK(has(a->api("GET", "", "/api/pair"), kPaired) && has(a->api("GET", "", "/api/pair"), kNone) && has(a->api("GET", ""), "\"step\":\"done\""));
        CHECK(!t.device->updateMode() && !t.flash.trial);
        // A second one: the first being done does not end it.
        CHECK(has(a->api("POST", "do=aside", "/api/pair"), "\"ok\":true"));
        a->run(20000);
        CHECK(has(a->api("GET", "", "/api/pair"), kWaits) && a->link.linkUp(a->now));
    }
    for (Step s : {Step::Check, Step::Restart, Step::Prepare, Step::Fast, Step::Send, Step::Verify, Step::Reboot, Step::Confirm}) {
        Timer t(3750, otherImage(0x56));
        std::unique_ptr<Air> a = withPair(t, 1000);
        startIt(*a);
        toStep(*a, s);
        std::unique_ptr<Air> b = withPair(t, a->now + 3000);
        a.reset();
        CHECK(has(b->api("GET", "", "/api/pair"), kPaired) && has(b->api("GET", "", "/api/pair"), kNone));
        b->run(ota::Device::kIdleMs + 60000);   // the timer leaves update mode by itself
        if (t.flash.trial) t.reboot(b->now);      // and its trial (firmware/src/boot_policy.h)
        CHECK(!t.device->updateMode() && !t.flash.trial);
        CHECK(has(b->api("POST", "do=aside", "/api/pair"), "\"ok\":true"));
        for (uint32_t end = b->now + 20000; b->now < end && !b->link.linkUp(b->now);) b->step();
        CHECK(b->link.linkUp(b->now));
        if (t.flash.image == newImage) continue;
        loadAndStart(*b);
        CHECK(finishes(*b, "started with a pair aside", "step", (unsigned)s));
        b->run(20);
        CHECK(has(b->api("GET", "", "/api/pair"), kPaired));
    }
    // It goes back to its old image: time to try again, then the pair.
    Timer t(3790);
    t.flash.rollBack = true;
    std::unique_ptr<Air> a = withPair(t, 1000);
    startIt(*a);
    a->runUpdate(400000);
    CHECK(a->updater.step() == Step::Failed);
    a->run(60000);
    CHECK(has(a->api("GET", "", "/api/pair"), kWaits));
    a->run(5 * 60000);
    CHECK(has(a->api("GET", "", "/api/pair"), kPaired));
    paired = was;
}

// The link follows another timer: nothing of the one before goes on.
static void testAnotherTimer() {
    for (bool held : {false, true}) {
        Timer t(3600, otherImage(0x53));
        Air a(t);
        loadAndStart(a);
        toStep(a, Step::Send);
        if (held) {
            a.deaf = true;
            a.runUpdate(120000);
            a.deaf = false;
            a.run(5000);
            CHECK(has(a.api("GET", ""), "\"resumable\":true"));
        }
        a.link.unpair();
        a.run(5);
        CHECK(a.updater.step() == Step::Failed && has(a.api("GET", ""), "\"resumable\":false") && !a.link.otaKnown());
        if (!held) CHECK(strstr(a.updater.error(), "another timer"));
    }
}

// The base station's own image next to the timer's update, as main.cpp does
// it: it comes in from a step on for ms, then waits its turn. The base
// station's flash is busy meanwhile. What became of it, and when.
struct Own {
    selfUpdate::Turn turn;
    const char* refused = nullptr;   // at the start, or while it came in
    const char* why = nullptr;       // of a drop
    unsigned starts = 0, drops = 0;
    uint32_t startedAt = 0;
    bool keptThen = false;           // at the start the timer had kept its image
    void comeIn(Air& a, uint32_t ms, uint32_t eraseMs = 45, uint32_t periodMs = 65) {
        refused = turn.begin(a.updater.step(), a.link.raceHold());
        a.eraseMs = eraseMs;
        a.erasePeriodMs = periodMs;
        for (uint32_t end = a.now + ms; !refused && a.now < end;) {
            a.step();
            refused = turn.against(a.updater.step(), a.link.raceHold());
        }
        a.eraseMs = 0;
        if (!refused) turn.written();
    }
    void run(Air& a, uint32_t ms) {
        for (uint32_t end = a.now + ms; a.now < end;) {
            a.step();
            switch (turn.step(a.updater.step(), a.link.raceHold(), &why)) {
            case selfUpdate::Turn::Go::Start:
                ++starts;
                startedAt = a.now;
                keptThen = a.updater.step() == Step::Done && !a.timer.flash.trial && a.timer.flash.image == newImage;
                break;
            case selfUpdate::Turn::Go::Drop: ++drops; break;
            default: break;
            }
        }
    }
};

// The modem does not come back to the link's modulation when every piece is
// there: the update ends, and goes on once the modem answers again.
static void testModemStuck() {
    for (const bool comesBack : {true, false}) {
        Timer t(2450);
        Air a(t);
        loadAndStart(a);
        toStep(a, Step::Verify);
        a.modemStuck = true;
        a.run(base::Updater::kVerifyMs - 1000);
        CHECK(a.updater.active());
        a.run(2000);
        CHECK(a.updater.step() == Step::Failed && a.updater.error() && !strcmp(a.updater.error(), "the modem did not switch its modulation"));
        if (!comesBack) {
            a.run(base::Updater::kHoldMs + 5000);
            CHECK(has(a.api("GET", ""), "\"active\":false") && t.flash.image != newImage);
            a.modemStuck = false;
            a.run(120000);
            CHECK(a.link.linkUp(a.now) && !a.link.paused());
            continue;
        }
        a.modemStuck = false;
        a.run(3000);
        CHECK(has(a.api("POST", "action=start"), "\"ok\":true"));
        a.runUpdate(400000);
        CHECK(a.updater.step() == Step::Done && t.flash.image == newImage);
    }
}

// The timer's trial is as long as without it, and the base station starts
// its own image only once the timer's is kept.
static void testOwnImageBeside() {
    uint32_t alone = 0;
    for (Step s : {Step::Idle, Step::Verify, Step::Reboot, Step::Confirm})   // Idle: without one
        for (uint32_t ms : {3000u, 20000u, 40000u}) {
            Timer t(2500);
            Air a(t);
            loadAndStart(a);
            Own own;
            uint32_t from = a.now;
            if (s != Step::Idle) {
                toStep(a, s);
                own.comeIn(a, ms);
                CHECK(!own.refused && own.turn.waits());
                if (ms == 3000) CHECK(a.updater.active() && !t.flash.confirms);
            }
            a.runUpdate(400000);
            CHECK(a.updater.step() == Step::Done && t.flash.image == newImage && !t.flash.trial);
            if (s == Step::Idle) {
                alone = a.now - from;
                continue;
            }
            own.run(a, 100);
            CHECK(own.starts == 1 && !own.drops && own.keptThen && !own.turn.waits());
            uint32_t took = own.startedAt - from;
            bool quick = took < alone + 1500 || ms > 15000;
            if (!quick) printf("  %s, %u ms: %u ms, without %u\n", base::stepName(s), ms, took, alone);
            CHECK(quick);
        }
    // A flash that takes its longest over every erase, and a poor link.
    for (unsigned loss : {0u, 25u}) {
        Timer t(2600);
        Air a(t);
        a.lossPct = loss;
        loadAndStart(a);
        toStep(a, Step::Verify);
        Own own;
        own.comeIn(a, 20000, 400, 420);
        CHECK(!own.refused);
        a.runUpdate(400000);
        own.run(a, 100);
        if (own.starts != 1) printf("  slow flash, %u %% lost: %s\n", loss, a.updater.error() ? a.updater.error() : "-");
        CHECK(own.starts == 1 && own.keptThen);
    }
}

// The timer's new image does not last, before or after the base station's
// own is written: that one is never started.
static void testOwnImageDropped() {
    for (bool late : {false, true})
        for (int how = 0; how < 4; ++how) {
            Timer t(2700);
            t.flash.rollBack = how == 0;   // the bootloader goes back at once
            Air a(t);
            loadAndStart(a);
            toStep(a, how == 0 ? Step::Reboot : Step::Confirm);
            Own own;
            own.comeIn(a, 200);
            CHECK(!own.refused && own.turn.waits());
            if (late) own.run(a, 6000);
            if (how == 1) t.reboot(a.now);              // it crashes on trial
            if (how == 2) a.deaf = true;                // it runs, and is not heard again
            if (how == 3) a.updater.cancel(a.now);
            own.run(a, 100000);
            if (a.updater.step() != Step::Failed) printf("  how %d, late %d: %s\n", how, late, base::stepName(a.updater.step()));
            CHECK(a.updater.step() == Step::Failed);
            CHECK(!own.starts && own.drops == 1 && !own.turn.waits());
            CHECK(own.why && strstr(own.why, "did not keep"));
            if (how < 2) CHECK(t.flash.image == oldImage);
        }
    // It fails while the image still comes in: the rest is refused.
    Timer t(2800);
    Air a(t);
    loadAndStart(a);
    toStep(a, Step::Confirm);
    a.updater.cancel(a.now + 1);
    Own own;
    own.comeIn(a, 100);
    CHECK(!own.refused);   // the timer's update is over: as without one
    Timer t2(2900);
    Air b(t2);
    loadAndStart(b);
    toStep(b, Step::Reboot);
    t2.flash.rollBack = true;
    Own own2;
    own2.comeIn(b, 20000);
    CHECK(own2.refused && strstr(own2.refused, "did not keep") && !own2.turn.waits());
}

// Not while pieces are sent, nor when an update starts or a race runs.
static void testOwnImageRefused() {
    Timer t(3000);
    Air a(t);
    loadAndStart(a);
    for (Step s : {Step::Check, Step::Restart, Step::Prepare, Step::Fast, Step::Send}) {
        toStep(a, s);
        selfUpdate::Turn turn;
        const char* why = turn.begin(s, nullptr);
        CHECK(why && strstr(why, "update is running"));
    }
    selfUpdate::Turn turn;
    const char* why = nullptr;
    using Go = selfUpdate::Turn::Go;
    CHECK(turn.step(Step::Done, nullptr, &why) == Go::No);           // nothing written
    CHECK(!strcmp(turn.begin(Step::Idle, "a race is running"), "a race is running"));
    CHECK(!turn.begin(Step::Idle, nullptr));                         // alone, as before
    turn.written();
    CHECK(turn.step(Step::Idle, nullptr, &why) == Go::Start && turn.step(Step::Idle, nullptr, &why) == Go::No);
    CHECK(!turn.begin(Step::Idle, nullptr));
    turn.written();
    CHECK(turn.step(Step::Verify, nullptr, &why) == Go::Drop);       // the timer's update began after it
    CHECK(!turn.begin(Step::Confirm, nullptr));
    turn.written();
    CHECK(turn.step(Step::Confirm, nullptr, &why) == Go::No && turn.waits());
    CHECK(turn.step(Step::Done, "a race is running", &why) == Go::Drop && !strcmp(why, "a race is running"));
    CHECK(!turn.begin(Step::Confirm, nullptr));
    turn.written();
    CHECK(turn.step(Step::Check, nullptr, &why) == Go::Drop);        // another update of the timer
}

// The base station loses its power with its own image written and waiting:
// it starts as it was, knows of no image, and keeps the timer's.
static void testPowerLostWhileWaiting() {
    for (bool written : {false, true}) {
        Timer t(3100);
        Air a(t);
        loadAndStart(a);
        toStep(a, Step::Confirm);
        Own own;
        if (written) own.comeIn(a, 200);
        else own.turn.begin(a.updater.step(), nullptr), a.run(200);   // half of it
        CHECK(own.turn.waits() == written && t.flash.trial);
        Air b(t);
        b.now = a.now + 3000;
        const char* why = nullptr;
        CHECK(b.updater.load(&b.store, &why));
        Own after;
        after.run(b, 40000);
        CHECK(!after.starts && !after.drops);
        CHECK(t.flash.image == newImage && !t.flash.trial && t.flash.confirms == 1);
    }
}

int main() {
    Bytes k = load("test_key.pub");
    memcpy(key, k.data(), sizeof key);
    oldImage = load("old.bin");
    newImage = load("new.bin");
    package = load("update.c5u");
    for (bool p : {false, true}) {
        paired = p;
        testDeltaUpdate(0);
        testDeltaUpdate(25);
        testFullUpdate();
        testPiecePace();
        testFastDropsMidway();
        testNoFastLink();
        testTimerSilentMidway();
        testStartAfterStall();
        testRolledBack();
        testRefusals();
        testCancel();
        testKeptAfterStop();
        testLogKept();
        testGapInAnyStep();
        testLastAckLost();
        testRestartAnswerLost();
        testTimerRestarts();
        testRestartsAtBegin();
        testGoesOn();
        testStationRestarts();
        testHoldEndsForRace();
        testModemRestartsInFast();
        testCommandsRefusedDuringUpdate();
        testOnePartPackage();
        testPairsWait();
        testCrowded();
        if (!p) testPairAside();
        testAnotherTimer();
        testModemStuck();
        testOwnImageBeside();
        testOwnImageDropped();
        testOwnImageRefused();
        testPowerLostWhileWaiting();
        if (fails) return printf("test_ota_link: %d failed, paired %d\n", fails, p), 1;
    }
    printf("test_ota_link: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
