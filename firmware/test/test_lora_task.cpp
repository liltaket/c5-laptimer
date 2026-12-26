// The timer's LoRa task (src/lora.cpp) with the SX1281 driver, against a
// simulated chip and stand-ins for the rest of the timer: commands refused
// with the reason, a chip that stops receiving, and an update with no radio.
#include "lora.cpp"

#include <setjmp.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// fixtures/ota/test_key.pub
const uint8_t ota::kPublicKey[ota::kPublicKeyBytes] = { 0x03, 0xa1, 0x07, 0xbf, 0xf3, 0xce, 0x10, 0xbe, 0x1d, 0x70, 0xdd, 0x18, 0xe7, 0x4b, 0xc0, 0x99, 0x67, 0xe4, 0xd6, 0x30, 0x9b, 0xa5, 0x0d, 0x5f, 0x1d, 0xdc, 0x86, 0x64, 0x12, 0x55, 0x31, 0xb8};

static int64_t nowUs = 1000000;
int64_t esp_timer_get_time() { return nowUs; }
void vTaskDelay(TickType_t ms) { nowUs += (int64_t)ms * 1000; }
static int restarts = 0;
void esp_restart() { ++restarts; }

struct Chip {
    static constexpr int kStandby = 2, kRx = 5;   // the status byte's modes
    uint8_t regs[0x1000] = {};
    int mode = kStandby, resets = 0;
    uint32_t steps = 0;   // the frequency's
    int sf = 0;
    uint32_t khz() const { return (uint32_t)(((uint64_t)steps * 52000 + (1 << 17)) >> 18); }
    uint16_t irq = 0;
    bool held = false, dead = false;
    bool deaf = false;   // says that it receives, and nothing gets through until it is reset
    std::vector<uint8_t> packet, buffer, sent;
    // What a reset the driver did not ask for does.
    int deafFor = 1;   // resets that it takes
    void reset() {
        mode = kStandby;
        irq = 0;
        if (deaf && !--deafFor) deaf = false, deafFor = 1;
        memset(regs, 0, sizeof regs);
    }
    void transfer(const uint8_t* t, uint8_t* r, size_t n) {
        if (r) memset(r, dead ? 0xFF : mode << 5 | 1 << 2, n);
        if (dead) return;
        unsigned reg = n > 2 ? (t[1] << 8 | t[2]) & 0xFFF : 0;
        switch (t[0]) {
        case 0x18: regs[reg] = t[3]; break;
        case 0x19: r[4] = regs[reg]; break;
        case 0x15: r[2] = (uint8_t)(irq >> 8), r[3] = (uint8_t)irq; break;
        case 0x97: irq = 0; break;
        case 0x80: mode = kStandby; break;
        case 0x86: steps = (uint32_t)(t[1] << 16 | t[2] << 8 | t[3]); break;
        case 0x82: mode = kRx; break;
        case 0x8B: sf = t[1] >> 4; break;
        case 0x1A: buffer.assign(t + 2, t + n); break;
        case 0x83: sent = buffer, irq = 1, mode = kStandby; break;
        case 0x17: r[2] = (uint8_t)packet.size(), r[3] = 0; break;
        case 0x1D: r[2] = 140, r[3] = 40; break;
        case 0x1B: for (size_t i = 3; i < n && i - 3 < packet.size(); ++i) r[i] = packet[i - 3]; break;
        case 0x1F: r[2] = 210; break;
        }
    }
} chip;
// The task watchdog: when the LoRa task was last alive, and a transfer that
// never ends, as the driver waits for ever.
static int watched = 0;
static int64_t aliveUs = 0;
int esp_task_wdt_add(TaskHandle_t) { ++watched, aliveUs = nowUs; return ESP_OK; }
int esp_task_wdt_reset() { CHECK(watched); aliveUs = nowUs; return ESP_OK; }   // ESP-IDF logs an error without the first
static bool hangs = false;
static jmp_buf hung;
int spi_device_transmit(spi_device_handle_t, spi_transaction_t* t) {
    if (hangs) longjmp(hung, 1);
    chip.transfer((const uint8_t*)t->tx_buffer, (uint8_t*)t->rx_buffer, t->length / 8);
    return ESP_OK;
}
static bool lineLost = false;   // DIO1 reads low until its pin is set up again
int gpio_get_level(gpio_num_t pin) { return pin == board::kLoraDio1 && chip.irq && (!lineLost || configuredPins >> pin & 1); }
int gpio_set_level(gpio_num_t pin, uint32_t level) {
    if (pin == board::kLoraNrst) {
        if (!level && !chip.held) chip.reset(), ++chip.resets;
        chip.held = !level;
    }
    return ESP_OK;
}

// The rest of the timer.
static bool scanning = false, receiverStopped = false;
static bool seatsBusy = false, onBattery = false, uploading = false, resting = false;
static const char* noRestart = nullptr;
static uint8_t lapRF = 0, shownRace = gate::kRaceStopped;
static racelogic::Session session;
static hw::Source source = hw::Source::Poe;
static std::vector<uint8_t> stored;   // its owner's pair
static std::string ownerName;
static bool onlyOwn = false;
static bool guestSettings = false;
static uint32_t ms() { return (uint32_t)(nowUs / 1000); }
namespace c5lt {
uint16_t bootId() { return 77; }
void markGood() {}
const char* restartSoon() { return race::active() ? "a round" : uploading ? "an upload" : noRestart; }
}
namespace eth { bool updating() { return uploading; } }
namespace timing {
bool scanning() { return ::scanning; }
bool receiverStopped() { return ::receiverStopped; }
find::View found;
void findChannel(bool on) { found.state = on ? find::State::Searching : find::State::Off; }
find::View channelFound() { return found; }
who::View heard;
void listen(bool on) { heard.on = on; }
who::View whoFlies() { return heard; }
static int busyFor = 0;   // the scan task, for so many questions
bool guest(bool on) {
    if (busyFor) return --busyFor, false;
    CHECK(on != guestSettings);
    guestSettings = on;
    return true;
}
}
namespace rest { bool active() { return resting; } }
namespace leds {
static sig::Pairing pairing = sig::Pairing::None;
static sig::RowColour row[sig::kRowColours];
static int told = 0;
void setUpdating(bool) {}
void updateTick() {}
bool canShow() { return source != hw::Source::Battery; }
void setPairing(sig::Pairing p, const sig::RowColour (&r)[sig::kRowColours]) { pairing = p, ++told, memcpy(row, r, sizeof row); }
}
namespace race {
const char* start(int32_t delay, bool final, uint8_t laps) {
    return !lapRF && session.start(ms(), (uint32_t)delay, final, laps) ? nullptr : "refused";
}
bool stop(const uint32_t* startMs) {
    if (startMs && session.anotherRound(*startMs)) return false;
    session.stop(ms());
    return true;
}
bool clear() { return session.clear(); }
bool setFormat(const racelogic::Format& f) { return session.setFormat(f); }
void setLinkLapRFRace(uint8_t state) { lapRF = state; }
uint8_t lapRFRace() { return lapRF; }
const char* underWay() { return lapRF || session.busy() ? "a race" : nullptr; }
bool active() { return lapRF || session.state() != racelogic::State::Idle; }
void snapshot(uint8_t* state, uint32_t* startMs) { *state = shownRace, *startMs = 0; }
void view(View& out) { out = View(); }
}
namespace webui {
bool seatSnapshot(laprf::SeatInfo* out, bool* current) {
    for (unsigned i = 0; i < laprf::kSeats; ++i) out[i] = laprf::SeatInfo();
    return *current = true;
}
bool queueSlot(unsigned, bool, uint16_t, uint16_t, int) { return !seatsBusy; }
detect::Mode mode = detect::Mode::Tuned;
bool queueChange(const detect::Change& c) {
    if (!seatsBusy && !c.calibrate && (c.has & detect::Change::kMode)) mode = c.mode;   // detectMode() counts it at once
    return !seatsBusy;
}
detect::Mode detectMode() { return mode; }
bool detectSnapshot(detect::Common* common, detect::SeatView (&seats)[detect::kSeats], bool* current) {
    *common = detect::Common();
    for (auto& s : seats) s = detect::SeatView();
    return *current = true;
}
}
namespace power {
void snapshot(hw::Power& out) { out = hw::Power(), out.source = source; }
bool setSettings(const hw::PowerSettings& s) { return s.maxMa <= 1024; }
bool turnOff() { return onBattery; }
}
namespace saving {
hw::SavingSettings get() { return {}; }
bool set(const hw::SavingSettings&) { return true; }
}
namespace gps {
void snapshot(hw::Gps& out) { out = hw::Gps(); }
bool toUtcUs(int64_t, int64_t*, uint32_t*) { return false; }
}
namespace pairesp {
uint32_t timerId() { return 0x01020304; }
void Store::load(Loaded& out) {
    if (!stored.empty()) memcpy(out.record, stored.data(), stored.size());
    out.n = stored.size();
    snprintf(out.name, sizeof out.name, "%s", ownerName.c_str());
    out.onlyOwn = onlyOwn;
}
Store::Loaded::~Loaded() {}
bool Store::save(const uint8_t* r, size_t n) { return stored.assign(r, r + n), ownerName.clear(), true; }
bool Store::saveName(const char* name) { return ownerName = name, true; }
bool Store::move(const uint8_t* r, size_t n) { return stored.assign(r, r + n), true; }
bool Store::saveOnlyOwn(bool on) { return onlyOwn = on, true; }
bool Store::erase() { return stored.clear(), ownerName.clear(), true; }
}
namespace ntp { bool utc(int64_t, int64_t*, uint32_t*) { return false; } }
namespace laplog {   // none saved: the link's part is in basestation/test/test_pairs.cpp
bool works() { return false; }
laps::Place newest() { return 0; }
bool page(laps::Place, gate::SavedPage*) { return false; }
void clear(laps::Place) {}
laps::Record date;
void told(const laps::Record& d) { date = d; }
}  // namespace laplog
namespace modelog {
bool works() { return false; }
bool page(laps::Place, gate::SavedPage*) { return false; }
}  // namespace modelog

static int updateRestarts = 0, normalRestarts = 0;
struct Platform : ota::Platform {
    void running(uint8_t (&id)[ota::kIdBytes], char (&version)[ota::kInfoVersion + 1], bool* onTrial) override {
        memset(id, 0, sizeof id);
        version[0] = 0;
        *onTrial = false;
    }
    bool readRunning(uint32_t, uint8_t*, size_t) override { return false; }
    uint32_t slotSize() override { return 1 << 20; }
    bool slotBegin(uint32_t) override { return true; }
    bool slotWrite(const uint8_t*, size_t) override { return true; }
    bool slotFinish() override { return true; }
    void slotAbort() override {}
    bool slotActivate() override { return true; }
    bool keepManifest(const uint8_t*) override { return true; }
    void restart(bool updateMode) override { ++(updateMode ? updateRestarts : normalRestarts); }
    void confirm() override {}
    ota::Error mayUpdate() override { return ota::Error::None; }
} platform_;
namespace otaesp {
ota::Platform& platform(unsigned (*)()) { return platform_; }
void restartIfAsked() {}
}

static void run(uint32_t forMs) {
    for (int64_t end = nowUs + (int64_t)forMs * 1000; nowUs < end; nowUs += 100000) lora::poll(nowUs);
}

// What the timer sends back to a packet, or nothing.
static std::vector<uint8_t> hears(const uint8_t* data, size_t n) {
    chip.sent.clear();
    chip.packet.assign(data, data + n);
    if (!chip.deaf) chip.irq |= 0x0002;
    lora::poll(nowUs);
    nowUs += 100000;
    return chip.sent;
}

// A poll with a command, and the timer's reply to it (none if deaf); sealed
// if there is a pair.
static seal::Base* pairedBase = nullptr;
static uint8_t seq = 0;
static uint16_t boot = 77;   // the timer boot polls name
static gate::Reply ask(uint8_t cmd = gate::kCmdNone, std::vector<uint8_t> args = {}, uint16_t ack = 0) {
    gate::Poll q;
    q.net = gate::kDefaultNet;
    q.boot = boot;
    q.ack = ack;
    q.cmd = cmd;
    q.cmdSeq = cmd ? ++seq : 0;
    q.argLen = (uint8_t)args.size();
    for (size_t i = 0; i < args.size(); ++i) q.args[i] = args[i];
    uint8_t out[sx::kMaxPayload], over[sx::kMaxPayload];
    size_t n = gate::encodePoll(q, 0, out, sizeof out);
    gate::Reply r;
    if (chip.mode != Chip::kRx || chip.deaf) return run(100), r;
    std::vector<uint8_t> back;
    if (pairedBase) {
        n = pairedBase->close(out, n, over, sizeof over);
        back = hears(over, n);
        CHECK(pairedBase->open(back.data(), back.size(), out, &n) == seal::Base::Got::Packet);
        back.assign(out, out + n);
    } else {
        back = hears(out, n);
    }
    lorapkt::Packet pkt;
    CHECK(lorapkt::decode(back.data(), back.size(), pkt) && gate::decodeReply(pkt, r));
    CHECK(!cmd || r.cmdAck == seq || cmd == gate::kCmdSetSlot);
    return r;
}
// Whether the status after a command says it was refused, and why.
static gate::Refusal refusal(uint8_t cmd, std::vector<uint8_t> args = {}) {
    gate::Reply r = ask(cmd, args);
    for (int i = 0; i < 20 && r.type != lorapkt::kTypeGateStatus; ++i) r = ask();
    CHECK(r.type == lorapkt::kTypeGateStatus && r.haveRefused);
    return r.refusedSeq == seq ? r.refused : gate::Refusal::None;
}

static void refusals() {
    using gate::Refusal;
    CHECK(refusal(gate::kCmdRaceStart, {0xFF}) == Refusal::BadArgs);
    lapRF = 1;
    CHECK(refusal(gate::kCmdRaceStart, {0, 0}) == Refusal::LapRFRace);
    CHECK(refusal(gate::kCmdCalibrate, {1, 0}) == Refusal::LapRFRace);
    CHECK(refusal(gate::kCmdCalibrate, {1, 1}) == Refusal::None);   // cancel
    CHECK(refusal(gate::kCmdLapRFRace, {0}) == Refusal::None && !lapRF);
    CHECK(refusal(gate::kCmdLapRFRace, {3}) == Refusal::BadArgs);
    CHECK(refusal(gate::kCmdRaceStart, {0, 0}) == Refusal::None);
    CHECK(refusal(gate::kCmdRaceStart, {0, 0}) == Refusal::RoundOn);
    CHECK(refusal(gate::kCmdRaceClear) == Refusal::RoundOn);
    CHECK(refusal(gate::kCmdCalibrate, {1, 0}) == Refusal::RoundOn && refusal(gate::kCmdCalibrate, {1, 1}) == Refusal::None);
    auto detectArgs = [](detect::Mode m) {
        detect::Change c = {};
        c.seat = -1;
        c.has = detect::Change::kMode;
        c.mode = m;
        uint8_t a[gate::kDetectArgs];
        gate::detectArgs(c, a);
        return std::vector<uint8_t>(a, a + sizeof a);
    };
    CHECK(refusal(gate::kCmdDetect, detectArgs(detect::Mode::Auto)) == Refusal::RoundOn);
    CHECK(refusal(gate::kCmdFind, {1}) == Refusal::RoundOn && refusal(gate::kCmdFind, {0}) == Refusal::None);
    uint8_t f[gate::kRaceFormatArgs];
    gate::raceFormatArgs(racelogic::Format(), f);
    std::vector<uint8_t> format(f, f + sizeof f);
    CHECK(refusal(gate::kCmdRaceFormat, format) == Refusal::RoundOn);
    CHECK(refusal(gate::kCmdRestart) == Refusal::RoundOn);
    uint32_t start = session.current()->startMs, other = start - 1;
    auto bytes = [](uint32_t v) { return std::vector<uint8_t>{(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; };
    CHECK(refusal(gate::kCmdRaceStop, bytes(other)) == Refusal::AnotherRound && race::active());
    CHECK(refusal(gate::kCmdRaceStop, bytes(start)) == Refusal::None && !race::active());
    CHECK(refusal(gate::kCmdRaceStop, bytes(other)) == Refusal::None);   // nothing to spare
    CHECK(refusal(gate::kCmdRaceStart, {0, 0}) == Refusal::None);
    CHECK(refusal(gate::kCmdRaceStop) == Refusal::None && !race::active());   // names no round: any
    CHECK(refusal(gate::kCmdRaceFormat, format) == Refusal::None);
    CHECK(refusal(gate::kCmdRaceFormat, {1}) == Refusal::BadArgs);
    CHECK(refusal(gate::kCmdRaceClear) == Refusal::None);
    CHECK(refusal(gate::kCmdSetSlot, {9, 1, 0, 0, 0, 0, 255}) == Refusal::BadArgs);
    CHECK(refusal(gate::kCmdCalibrate, {1, 0}) == Refusal::None);
    CHECK(refusal(gate::kCmdCalibrate, {0, 0}) == Refusal::BadArgs && refusal(gate::kCmdCalibrate, {1, 2}) == Refusal::BadArgs);
    CHECK(refusal(gate::kCmdFind, {1}) == Refusal::None && timing::found.state == find::State::Searching);
    CHECK(refusal(gate::kCmdFind, {2}) == Refusal::BadArgs && refusal(gate::kCmdFind) == Refusal::BadArgs);
    CHECK(refusal(gate::kCmdFind, {0}) == Refusal::None && timing::found.state == find::State::Off);
    CHECK(refusal(gate::kCmdListen, {1}) == Refusal::Failed && !timing::heard.on);
    timing::heard.works = true;
    CHECK(refusal(gate::kCmdListen, {1}) == Refusal::None && timing::heard.on);
    CHECK(refusal(gate::kCmdListen, {2}) == Refusal::BadArgs && refusal(gate::kCmdListen) == Refusal::BadArgs && timing::heard.on);
    CHECK(refusal(gate::kCmdListen, {0}) == Refusal::None && !timing::heard.on);
    webui::mode = detect::Mode::Auto;   // nothing to calibrate
    CHECK(refusal(gate::kCmdCalibrate, {1, 0}) == Refusal::NotTuned && refusal(gate::kCmdCalibrate, {1, 1}) == Refusal::None);
    CHECK(refusal(gate::kCmdDetect, detectArgs(detect::Mode::Tuned)) == Refusal::None);
    CHECK(refusal(gate::kCmdCalibrate, {1, 0}) == Refusal::None);   // right behind its mode
    CHECK(refusal(gate::kCmdDetect, {1}) == Refusal::BadArgs);
    CHECK(refusal(gate::kCmdPower, {1}) == Refusal::BadArgs);
    CHECK(refusal(gate::kCmdSaving, {1}) == Refusal::BadArgs);
    CHECK(refusal(gate::kCmdPowerOff) == Refusal::NotOnBattery);
    onBattery = true;
    CHECK(refusal(gate::kCmdPowerOff) == Refusal::None);
    CHECK(refusal(200) == Refusal::Unknown);
    // The time for the saved laps: of this start only.
    laps::Record date;
    uint8_t args[gate::kTimeArgs];
    auto tell = [&](uint16_t boot, uint8_t from) {
        laps::dateRecord(boot, 5000, 1798012345000, from, &date);
        gate::timeArgs(date, args);
        return refusal(gate::kCmdTime, {args, args + sizeof args});
    };
    CHECK(tell((uint16_t)(c5lt::bootId() + 1), 1) == Refusal::BadArgs && tell(c5lt::bootId(), 0) == Refusal::BadArgs);
    CHECK(laplog::date.kind == laps::Kind::None && tell(c5lt::bootId(), 1) == Refusal::None && laplog::date == date);
    CHECK(refusal(gate::kCmdRestart) == Refusal::None);
    uploading = true;
    CHECK(refusal(gate::kCmdRestart) == Refusal::Updating);
    uploading = false;
    noRestart = "no memory";
    CHECK(refusal(gate::kCmdRestart) == Refusal::Failed);
    noRestart = nullptr;
    // A pass the base station has not had: not lost to a restart.
    lora::pass(0, 1000000, 900, 5658);
    gate::Pass kept;
    CHECK(lora::keptPass(1, &kept) && kept.mhz == 5658 && kept.ms == 1000);
    gate::Reply r = ask(gate::kCmdRestart);
    CHECK(r.type == lorapkt::kTypeGatePasses && r.count == 1);
    ask(gate::kCmdNone, {}, r.passes[0].id);
    r = ask(gate::kCmdNone, {}, r.passes[0].id);
    CHECK(r.type == lorapkt::kTypeGateStatus && r.refusedSeq == seq && r.refused == Refusal::PassesWaiting);
    resting = true;
    CHECK(refusal(gate::kCmdRestart) == Refusal::None);
    CHECK(ask().resting);
    // For the power plan: a base station is there while it asks.
    CHECK(lora::heardWithin(60000));
    const int64_t then = nowUs;
    nowUs += 59 * 1000000LL;
    CHECK(lora::heardWithin(60000));
    nowUs += 2 * 1000000LL;
    CHECK(!lora::heardWithin(60000));
    nowUs += 30 * 86400 * 1000000LL;   // half of what the clock's 32 bits hold and more
    CHECK(!lora::heardWithin(60000));
    nowUs = then;
    resting = false;
    // The receiver: unknown until the scan runs.
    CHECK(!ask().receiverStopped.known);
    scanning = true;
    r = ask();
    CHECK(r.receiverStopped.known && !r.receiverStopped.value);
    scanning = false, receiverStopped = true;
    r = ask();
    CHECK(r.receiverStopped.known && r.receiverStopped.value);
    receiverStopped = false;
    // A seat the scan has no room for yet is not confirmed: sent again.
    seatsBusy = true;
    r = ask(gate::kCmdSetSlot, {0, 1, 0x1A, 0x16, 0x84, 0x03, 255});
    CHECK(r.cmdAck != seq);
    seatsBusy = false;
}

// A base station that starts during a race is given only the race's passes,
// and the last before it.
static void startsInRace() {
    auto starts = [] {   // polls as a base station that has just started, until passes come
        gate::Reply r;
        uint16_t was = boot;
        boot = 0;
        r = ask();
        boot = was;
        for (int i = 0; i < 4 && r.type != lorapkt::kTypeGatePasses; ++i) r = ask();
        return r;
    };
    auto olderKept = [] {
        gate::Reply r = ask(gate::kCmdNone, {}, 3);
        for (int i = 0; i < 8 && r.type != lorapkt::kTypeGateStatus; ++i) r = ask(gate::kCmdNone, {}, 3);
        CHECK(r.type == lorapkt::kTypeGateStatus);
        return r.olderKept;
    };
    ask(gate::kCmdNone, {}, 1);
    lora::pass(1, nowUs, 900, 5658);
    run(10000);
    CHECK(ask(gate::kCmdLapRFRace, {2}).cmdAck == seq);
    lora::pass(2, nowUs, 900, 5658);
    ask(gate::kCmdNone, {}, 3);
    gate::Reply r = starts();
    CHECK(r.count == 2 && r.passes[0].id == 2);   // the last before it too
    CHECK(olderKept());
    ask(gate::kCmdLapRFRace, {0}, 3);
    r = starts();
    CHECK(r.count == 3 && r.passes[0].id == 1);
    CHECK(!olderKept());
}

// A chip that resets itself still answers on SPI, but hears nothing.
static void deafChip() {
    ask();
    int before = chip.resets;
    run(2800);
    CHECK(chip.resets == before && chip.mode == Chip::kRx);
    chip.reset();
    run(4000);
    CHECK(chip.resets > before && chip.mode == Chip::kRx);
    CHECK(ask().boot == 77);
    hw::Lora l;
    lora::snapshot(l);
    CHECK(!strcmp(l.state, "rx") && !l.error);
}

// One that says it receives but hears nothing, also when it is set up again
// for another speed: only its reset pin helps.
static void deafInReceive() {
    const auto state = [] {
        hw::Lora l;
        lora::snapshot(l);
        return l;
    };
    // Never at the pace of a base station, and with longer pauses each poll is
    // answered all the same.
    int before = chip.resets;
    for (int i = 0; i < 30; ++i) {
        CHECK(ask().boot == 77);
        run(2700);
    }
    CHECK(chip.resets == before);
    for (int i = 0; i < 30; ++i) {
        CHECK(ask().boot == 77);
        run(9000);
    }
    CHECK(chip.resets == before + 60);
    CHECK(ask().boot == 77);

    // In a round, with a pass that the base station has not had.
    CHECK(refusal(gate::kCmdRaceStart, {0, 0}) == gate::Refusal::None && race::active());
    lora::pass(4, nowUs, 900, 5658);
    const uint16_t last = (uint16_t)(lora::nextPass() - 1);
    before = chip.resets;
    chip.deaf = true;
    CHECK(ask().boot != 77);
    run(2500);
    CHECK(chip.resets == before && chip.mode == Chip::kRx);
    run(600);
    CHECK(chip.resets == before + 1 && !chip.deaf && chip.mode == Chip::kRx && chip.sf == 10 && chip.khz() == 2482000);
    CHECK(ask().boot == 77 && race::active() && !restarts);
    gate::Pass kept;
    CHECK(lora::keptPass(last, &kept) && kept.mhz == 5658);
    ask(gate::kCmdNone, {}, last);
    CHECK(refusal(gate::kCmdRaceStop) == gate::Refusal::None && !race::active());

    // A packet waits in the chip, and its DIO1 does not come through.
    configuredPins = 0, lineLost = true;
    chip.irq |= 0x0002;
    run(11000);
    CHECK(ask().boot == 77);
    lineLost = false;

    // One that the first reset does not cure: then after 5 s, and every 10 s.
    chip.deafFor = 3;
    chip.deaf = true;
    before = chip.resets;
    const int64_t from = nowUs;
    std::vector<int> at;
    for (int was = before; nowUs - from < 40000000; run(100))
        if (chip.resets != was) was = chip.resets, at.push_back((int)((nowUs - from) / 1000000));
    CHECK((at == std::vector<int>{2, 7, 17, 27, 37} || at == std::vector<int>{3, 8, 18, 28, 38}) && !chip.deaf);
    CHECK(ask().boot == 77);

    // With no base station there: as often for as long as it is quiet, and it
    // receives and measures in between.
    before = chip.resets;
    int away = 0;
    for (int i = 0; i < 36000; ++i) run(100), away += chip.mode != Chip::kRx;
    CHECK(chip.resets - before <= 361 && chip.resets - before >= 300 && !away);
    CHECK(!strcmp(state().state, "rx") && !state().error && state().noiseDbm.known);
    CHECK(ask().boot == 77);

    // A radio that fails after long quiet is tried again as soon as ever.
    for (int i = 0; i < 3; ++i) {
        run(300000);
        chip.dead = true;
        while (strcmp(state().state, "error")) run(100);
        chip.dead = false;
        run(1100);
        CHECK(!strcmp(state().state, "rx") && ask().boot == 77);
    }
}

// A task that hangs is not alive for the watchdog, which restarts the timer
// after 5 s; one that waits for the chip or has none is.
static void watchdog() {
    run(1000);
    CHECK(!watched);   // not before the scan runs: the start holds the task up
    lora::watch();
    CHECK(watched == 1);
    auto alive = [](uint32_t forMs) {
        int64_t longest = 0;
        for (int64_t end = nowUs + (int64_t)forMs * 1000; nowUs < end; run(100)) longest = std::max(longest, nowUs - aliveUs);
        return longest < 1000000;
    };
    CHECK(alive(20000));
    chip.dead = true;
    CHECK(alive(130000));
    chip.dead = false;
    run(61000);
    CHECK(alive(5000) && chip.mode == Chip::kRx);
    // Another task keeps the radio.
    int64_t before = aliveUs;
    taken = true;
    run(6000);
    CHECK(aliveUs == before);
    taken = false;
    run(100);
    CHECK(alive(3000));
    // In a child: the task does not come back from this.
    const pid_t child = fork();
    if (!child) {
        hangs = true;
        if (!setjmp(hung)) run(6000), _exit(1);   // no transfer at all
        _exit(aliveUs < nowUs ? 0 : 1);   // the round that hung did not count
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
}

// Paired by a base station through the radio, then answers that one only, on
// the pair's channel, and the rest of the task as before.
static void hello(seal::Base& end) {
    uint8_t out[sx::kMaxPayload];
    size_t n = end.hello(out, sizeof out);
    const std::vector<uint8_t> back = hears(out, n);
    CHECK(end.open(back.data(), back.size(), out, &n) == seal::Base::Got::Session && chip.mode == Chip::kRx);
}

// Packets the radio could not read are told apart in the status.
static void badPackets() {
    const auto status = [] {
        gate::Reply r = ask();
        for (int i = 0; i < 20 && r.type != lorapkt::kTypeGateStatus; ++i) r = ask();
        CHECK(r.type == lorapkt::kTypeGateStatus && r.haveBad);
        return r;
    };
    const gate::Reply before = status();
    chip.irq |= 0x0020;   // a broken header
    run(100);
    CHECK(!chip.irq);
    for (int i = 0; i < 2; ++i) chip.irq |= 0x0042, run(100);   // a bad CRC
    const gate::Reply after = status();
    CHECK((uint8_t)(after.badHeader - before.badHeader) == 1 && (uint8_t)(after.badCrc - before.badCrc) == 2);
}

// The faster speed: from the moment named, for as long as polls come.
static void near() {
    const auto go = [](uint32_t from, uint16_t hold) {
        uint8_t a[gate::kNearArgs];
        gate::nearArgs(from, hold, a);
        return std::vector<uint8_t>(a, a + sizeof a);
    };
    // Not offered for now (gateState), and still taken.
    gate::Reply r = ask();
    for (int i = 0; i < 20 && r.type != lorapkt::kTypeGateStatus; ++i) r = ask();
    CHECK(r.type == lorapkt::kTypeGateStatus && r.givesOlder && !r.goesNear);
    CHECK(refusal(gate::kCmdNear, go(ms() + 1000, 6000)) == gate::Refusal::BadArgs);
    CHECK(refusal(gate::kCmdNear, go(ms() + 20000, 2000)) == gate::Refusal::BadArgs);
    CHECK(refusal(gate::kCmdNear, go(ms() - 3000, 2000)) == gate::Refusal::BadArgs);
    CHECK(refusal(gate::kCmdNear, {1}) == gate::Refusal::BadArgs && chip.sf == 10);
    ask(gate::kCmdNear, go(ms() + 1000, 2000));
    run(700);
    CHECK(chip.sf == 10);
    run(400);
    CHECK(chip.sf == 8 && chip.mode == Chip::kRx);
    for (int i = 0; i < 5; ++i) ask(), run(1500);
    CHECK(chip.sf == 8);
    run(700);
    CHECK(chip.sf == 10 && chip.mode == Chip::kRx);
    // Told that it is over: once that is answered.
    ask(gate::kCmdNear, go(ms(), 2000));
    CHECK(chip.sf == 8);
    ask(gate::kCmdNear, go(ms(), 0));
    CHECK(chip.sf == 10 && chip.mode == Chip::kRx);
}

static void paired() {
    pairing::Base base(rng::fill);
    auto step = [&] {   // the base station's next packet, and what the timer says within a moment
        uint8_t out[sx::kMaxPayload];
        const size_t n = base.poll(ms(), out, sizeof out);
        if (!n) return nowUs += 100000, (void)lora::poll(nowUs);
        base.sendDone(ms());
        std::vector<uint8_t> back = hears(out, n);
        for (int i = 0; i < 8 && back.empty(); ++i) lora::poll(nowUs), nowUs += 100000, back = chip.sent;
        lorapkt::Packet p;
        if (lorapkt::decode(back.data(), back.size(), p)) base.received(p, -40, ms());
        CHECK(chip.mode == Chip::kRx);
    };
    lora::Paired shown;
    CHECK(lora::paired(shown) && shown.is == pairing::Keeper::Is::Unowned && shown.khz == 2482000 && chip.khz() == 2482000);
    base.find(ms());
    for (int i = 0; i < 5; ++i) step();
    CHECK(base.found() == 1 && base.at(0).id == 0x01020304 && base.at(0).no == pairing::No::None);
    source = hw::Source::Battery;   // no power for its lights
    run(1000);
    base.start(base.at(0).id, 0, ms());
    step();
    CHECK(base.refusal() == pairing::No::Dark);
    source = hw::Source::Poe;
    run(1000);
    CHECK(lora::paired(shown) && shown.look == pairing::Keeper::Look::None);
    CHECK(lora::removeOwner());   // nobody's
    base.start(base.at(0).id, 0, ms());
    step(), step();
    CHECK(base.state() == pairing::Base::State::Row);
    CHECK(lora::paired(shown) && shown.look == pairing::Keeper::Look::Row && shown.row == base.row());
    // The lights are told once, the page's own colours in its order.
    CHECK(leds::pairing == sig::Pairing::Row && leds::told == 1);
    for (int i = 0; i < sig::kRowColours; ++i) CHECK((int)leds::row[i] == (int)base.row().at[i]);
    run(pairing::kTurnMs);
    CHECK(base.add(3, ms()));
    step();
    CHECK(base.state() == pairing::Base::State::Added && stored.size() == pairing::kRecordBytes);
    run(200);
    CHECK(lora::paired(shown) && shown.is == pairing::Keeper::Is::Owned && shown.made == 1 && shown.khz == 2483200 && chip.khz() == 2483200);
    CHECK(leds::pairing == sig::Pairing::None && leds::told == 2);
    // Nothing unsealed; a poll of a session it does not have asks for a hello.
    static seal::Base sealed(gate::kDefaultNet);
    sealed.pair(base.pair(), rng::fill);
    seal::Timer before(gate::kDefaultNet);
    before.pair(base.pair(), rng::fill);
    uint8_t out[sx::kMaxPayload], opened[sx::kMaxPayload];
    size_t n = sealed.hello(out, sizeof out);
    CHECK(before.open(out, n, opened, &n) == seal::Timer::Got::Answer &&
          sealed.open(opened, n, out, &n) == seal::Base::Got::Session);
    gate::Poll q;
    q.net = gate::kDefaultNet;
    q.boot = boot;
    q.cmd = gate::kCmdRaceStart;
    q.cmdSeq = ++seq;
    q.argLen = 2;
    n = gate::encodePoll(q, 0, out, sizeof out);
    CHECK(hears(out, n).empty() && !race::active() && chip.mode == Chip::kRx);
    n = sealed.close(out, n, opened, sizeof opened);
    std::vector<uint8_t> back = hears(opened, n);
    CHECK(!race::active() && sealed.open(back.data(), back.size(), out, &n) == seal::Base::Got::Ask);
    hello(sealed);
    pairedBase = &sealed;
    CHECK(ask().boot == boot);
    // An update's piece has no tag, so anybody can send one: no ack for it.
    // Its base station asks for the ack, and nobody else can.
    const uint8_t byte = 1;
    ota::Data piece;
    piece.net = gate::kDefaultNet, piece.boot = boot, piece.ackNow = true, piece.len = 1, piece.bytes = &byte;
    n = ota::encodeData(piece, 0, out, sizeof out);
    n = sealed.close(out, n, opened, sizeof opened);
    CHECK(n && hears(opened, n).empty() && chip.mode == Chip::kRx);
    n = ota::encodeAckReq(gate::kDefaultNet, boot, 0, out, sizeof out);
    n = sealed.close(out, n, opened, sizeof opened);
    back = hears(opened, n);
    CHECK(sealed.open(back.data(), back.size(), out, &n) == seal::Base::Got::Packet && out[2] == lorapkt::kTypeOtaAck);
    CHECK(refusal(gate::kCmdRaceStart, {0, 0}) == gate::Refusal::None && race::active());
    CHECK(lora::removeOwner() && !stored.empty());   // not during a round
    ask(gate::kCmdRaceStop);
    CHECK(!race::active());
    CHECK(refusal(gate::kCmdOwner, {'K', 'i', 'm'}) == gate::Refusal::None && ownerName == "Kim");
    CHECK(refusal(gate::kCmdOwner, {'"'}) == gate::Refusal::BadArgs && refusal(gate::kCmdOwner, std::vector<uint8_t>(25, 'a')) == gate::Refusal::BadArgs);

    // Not while its owner says so.
    CHECK(refusal(gate::kCmdOnlyOwn, {2}) == gate::Refusal::BadArgs && refusal(gate::kCmdOnlyOwn) == gate::Refusal::BadArgs && !onlyOwn);
    CHECK(refusal(gate::kCmdRaceStop) == gate::Refusal::None);
    ask(gate::kCmdOnlyOwn, {1});
    CHECK(onlyOwn);
    hello(sealed);   // it says so at once
    CHECK(sealed.said() & seal::kOnlyOwn);
    base.start(0x01020304, 3, ms());
    step();
    CHECK(base.refusal() == pairing::No::Own && !guestSettings);
    ask(gate::kCmdOnlyOwn, {0});
    hello(sealed);
    CHECK(!onlyOwn && !(sealed.said() & seal::kOnlyOwn));
    // Somebody else uses it, also with dark lights and its owner there.
    // Nothing of them is stored, and the page and the lights show no row.
    source = hw::Source::Battery;
    const std::vector<uint8_t> was = stored;
    base.start(0x01020304, 3, ms());
    for (int k = 0; k < 20 && base.state() != pairing::Base::State::Row; ++k) step();   // kEveryMs after the last one
    CHECK(base.state() == pairing::Base::State::Row && lora::paired(shown) && shown.look == pairing::Keeper::Look::None && leds::pairing == sig::Pairing::None);
    CHECK(base.add(2, ms()));
    timing::busyFor = 1;   // told again
    step();
    run(100);
    CHECK(base.state() == pairing::Base::State::Added && stored == was && guestSettings);
    CHECK(lora::paired(shown) && shown.guest && shown.made == 2 && !strcmp(shown.owner, "Kim") && !*shown.guestName);
    static seal::Base guest(gate::kDefaultNet);
    guest.pair(base.pair(), rng::fill);
    // On both channels by turns, and mostly on the guest's, who is heard of now and then.
    int there = 0, here = 0;
    for (int i = 0; i < 1000; ++i) {
        if (i % 300 == 0) hello(guest);
        run(100), here += chip.khz() == 2482600, there += chip.khz() == 2483200;
    }
    CHECK(here + there == 1000 && there >= 50 && there <= 80);
    // The guest runs races and gives itself a name; what lasts is the owner's.
    hello(guest);
    CHECK(guest.said() & seal::kBorrowed);
    pairedBase = &guest;
    CHECK(refusal(gate::kCmdOwner, {'A', 'l', 'e', 'x'}) == gate::Refusal::None && lora::paired(shown) && !strcmp(shown.guestName, "Alex") && ownerName == "Kim");
    CHECK(refusal(gate::kCmdRaceStart, {0, 0}) == gate::Refusal::None && race::active());
    for (uint8_t cmd = gate::kCmdNone + 1; cmd <= gate::kCmdOtaConfirm; ++cmd)
        if (cmd <= gate::kCmdLast || cmd >= gate::kCmdOtaInfo)
            if (!gate::forGuests(cmd)) CHECK(refusal(cmd, std::vector<uint8_t>(4)) == gate::Refusal::Borrowed);
    CHECK(ask(gate::kCmdOtaInfo).type == lorapkt::kTypeGateOta && !updateRestarts && !normalRestarts);
    // Its owner hears who has it, and nothing they ask for is done but to
    // take it back, and to stop the round if they say so.
    hello(sealed);
    CHECK(!(sealed.said() & seal::kBorrowed));
    pairedBase = &sealed;
    shownRace = gate::kRaceRunning;
    gate::Reply told = ask();
    shownRace = gate::kRaceStopped;
    CHECK(told.type == lorapkt::kTypeGateLent && !strcmp(told.lentTo, "Alex") && told.race == gate::kRaceRunning && told.boot == boot && told.lentMore);
    q.cmd = gate::kCmdRaceStop, q.argLen = 0, q.cmdSeq = 200;
    n = gate::encodePoll(q, 0, out, sizeof out);
    n = sealed.close(out, n, opened, sizeof opened);
    CHECK(!hears(opened, n).empty() && race::active());
    q.cmd = gate::kCmdTake, q.cmdSeq = 202, q.argLen = 1, q.args[0] = 1;   // after the round
    n = gate::encodePoll(q, 0, out, sizeof out);
    n = sealed.close(out, n, opened, sizeof opened);
    CHECK(!hears(opened, n).empty() && race::active() && lora::paired(shown) && shown.guest);
    q.argLen = 0, q.cmdSeq = 201;
    n = gate::encodePoll(q, 0, out, sizeof out);
    n = sealed.close(out, n, opened, sizeof opened);
    CHECK(!hears(opened, n).empty() && !race::active() && lora::paired(shown) && shown.guest);
    // The guest is told, once it has its passes, and the timer is its owner's with their settings.
    pairedBase = &guest;
    CHECK(ask().type != lorapkt::kTypeGateLent && lora::paired(shown) && shown.guest);   // time for the round's end
    run(pairing::kBackLeastMs);
    told = ask();
    CHECK(told.type == lorapkt::kTypeGateLent && !strcmp(told.lentTo, "Kim") && lora::paired(shown) && !shown.guest && !guestSettings);
    run(200);
    CHECK(shown.is == pairing::Keeper::Is::Owned && chip.khz() == 2483200 && stored == was);
    run(pairing::kWasMs);   // told so until then
    n = guest.hello(out, sizeof out);
    CHECK(hears(out, n).empty());
    pairedBase = &sealed;
    hello(sealed);
    CHECK(ask(gate::kCmdTake).cmdAck == seq);   // once more: nothing to do
    badPackets();
    near();

    // The page removes its owner.
    CHECK(!lora::removeOwner() && stored.empty() && ownerName.empty());
    run(200);
    CHECK(lora::paired(shown) && shown.is == pairing::Keeper::Is::Unowned && chip.khz() == 2482000);
    stored = was;   // for the test after this one, which starts again
    source = hw::Source::Poe;
}

// Update mode takes no other command, and ends by itself, also when the
// radio does not start.
static void updateMode() {
    uint8_t manifest[ota::kManifestBytes], key[ota::kPublicKeyBytes];
    FILE* f = fopen("test/fixtures/ota/full.manifest", "rb");
    CHECK(f && fread(manifest, 1, sizeof manifest, f) == sizeof manifest);
    if (f) fclose(f);
    f = fopen("test/fixtures/ota/test_key.pub", "rb");
    CHECK(f && fread(key, 1, sizeof key, f) == sizeof key && !memcmp(key, ota::kPublicKey, sizeof key));
    if (f) fclose(f);
    lora::radio.powerDown();
    free(lora::hal.buf);   // the timer starts again
    delete lora::keeper;
    // No memory for the task that writes the pieces: a normal start at once.
    const pid_t child = fork();
    if (!child) {
        noTask = "update";
        lora::beginUpdate(manifest);
        _exit(restarts == 1 ? 0 : 1);
    }
    int status;
    CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    watched = 0;
    CHECK(lora::beginUpdate(manifest));
    CHECK(watched == 1);   // nothing else ends update mode if the task hangs
    run(2000);
    CHECK(chip.khz() == 2482000 && lora::keeper->is() == pairing::Keeper::Is::Owned);   // the pair, on everybody's channel
    hello(*pairedBase);
    CHECK(refusal(gate::kCmdRaceStart, {0, 0}) == gate::Refusal::Updating && !race::active());
    CHECK(refusal(gate::kCmdRestart) == gate::Refusal::Updating);
    // Forget is not taken here, and not said to be done: the base station
    // would forget the only key.
    gate::Poll q;
    uint8_t out[sx::kMaxPayload], over[sx::kMaxPayload];
    q.net = gate::kDefaultNet, q.boot = boot, q.cmd = gate::kCmdUnpair, q.cmdSeq = ++seq;
    size_t n = gate::encodePoll(q, 0, out, sizeof out);
    n = pairedBase->close(out, n, over, sizeof over);
    const std::vector<uint8_t> back = hears(over, n);
    CHECK(pairedBase->open(back.data(), back.size(), out, &n) == seal::Base::Got::Packet);
    lorapkt::Packet pkt;
    gate::Reply r;
    CHECK(lorapkt::decode(out, n, pkt) && gate::decodeReply(pkt, r) && r.cmdAck != seq);
    CHECK(!stored.empty() && lora::keeper->is() == pairing::Keeper::Is::Owned);
    chip.dead = true;
    run(ota::Device::kIdleMs - 5000);
    CHECK(!normalRestarts);
    run(10000);
    CHECK(normalRestarts == 1 && !updateRestarts && !restarts);
}

int main() {
    const uint8_t seed[rng::kSeed] = {7};
    rng::seed(seed);
    CHECK(lora::nextPass() == 1);
    lora::begin();
    run(1000);
    refusals();
    startsInRace();
    deafChip();
    deafInReceive();
    watchdog();
    paired();
    updateMode();
    printf("test_lora_task: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
