// The timer's LoRa task (src/lora.cpp) with the SX1281 driver, against a
// simulated chip and stand-ins for the rest of the timer: commands refused
// with the reason, a chip that stops receiving, and an update with no radio.
#include "lora.cpp"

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
    uint16_t irq = 0;
    bool held = false, dead = false;
    std::vector<uint8_t> packet, buffer, sent;
    // What a reset the driver did not ask for does.
    void reset() {
        mode = kStandby;
        irq = 0;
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
        case 0x82: mode = kRx; break;
        case 0x1A: buffer.assign(t + 2, t + n); break;
        case 0x83: sent = buffer, irq = 1, mode = kStandby; break;
        case 0x17: r[2] = (uint8_t)packet.size(), r[3] = 0; break;
        case 0x1D: r[2] = 140, r[3] = 40; break;
        case 0x1B: for (size_t i = 3; i < n && i - 3 < packet.size(); ++i) r[i] = packet[i - 3]; break;
        case 0x1F: r[2] = 210; break;
        }
    }
} chip;
int spi_device_transmit(spi_device_handle_t, spi_transaction_t* t) {
    chip.transfer((const uint8_t*)t->tx_buffer, (uint8_t*)t->rx_buffer, t->length / 8);
    return ESP_OK;
}
int gpio_get_level(gpio_num_t pin) { return pin == board::kLoraDio1 && chip.irq; }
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
static uint8_t lapRF = 0;
static racelogic::Session session;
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
}
namespace rest { bool active() { return resting; } }
namespace leds { void setUpdating(bool) {} void updateTick() {} }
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
void snapshot(uint8_t* state, uint32_t* startMs) { *state = 0, *startMs = 0; }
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
void snapshot(hw::Power& out) { out = hw::Power(); }
bool setSettings(const hw::PowerSettings& s) { return s.maxMa <= 1024; }
bool turnOff() { return onBattery; }
}
namespace saving {
hw::SavingSettings get() { return {}; }
bool set(const hw::SavingSettings&) { return true; }
}
namespace gps {
void snapshot(hw::Gps& out) { out = hw::Gps(); }
bool toUtcUs(int64_t, int64_t*) { return false; }
}
namespace ntp { bool utc(int64_t, int64_t*, uint32_t*) { return false; } }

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
    chip.irq |= 0x0002;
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
    if (chip.mode != Chip::kRx) return r;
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
    CHECK(refusal(gate::kCmdRestart) == Refusal::None);
    uploading = true;
    CHECK(refusal(gate::kCmdRestart) == Refusal::Updating);
    uploading = false;
    noRestart = "no memory";
    CHECK(refusal(gate::kCmdRestart) == Refusal::Failed);
    noRestart = nullptr;
    // A pass the base station has not had: not lost to a restart.
    lora::pass(0, 1000000, 900);
    gate::Reply r = ask(gate::kCmdRestart);
    CHECK(r.type == lorapkt::kTypeGatePasses && r.count == 1);
    ask(gate::kCmdNone, {}, r.passes[0].id);
    r = ask(gate::kCmdNone, {}, r.passes[0].id);
    CHECK(r.type == lorapkt::kTypeGateStatus && r.refusedSeq == seq && r.refused == Refusal::PassesWaiting);
    resting = true;
    CHECK(refusal(gate::kCmdRestart) == Refusal::None);
    CHECK(ask().resting);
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
    lora::pass(1, nowUs, 900);
    run(10000);
    CHECK(ask(gate::kCmdLapRFRace, {2}).cmdAck == seq);
    lora::pass(2, nowUs, 900);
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
    run(60000);
    CHECK(chip.resets == before && chip.mode == Chip::kRx);
    chip.reset();
    run(4000);
    CHECK(chip.resets > before && chip.mode == Chip::kRx);
    CHECK(ask().boot == 77);
    hw::Lora l;
    lora::snapshot(l);
    CHECK(!strcmp(l.state, "rx") && !l.error);
}

// Paired: answers its own base station only, and the rest of the task as
// before.
static void random(uint8_t* out, size_t n) {
    static uint32_t x = 88172645u;
    while (n--) x ^= x << 13, x ^= x >> 17, x ^= x << 5, *out++ = (uint8_t)x;
}
static void paired() {
    seal::Pair p;
    p.net = 0x5A17;
    random(p.key, sizeof p.key);
    static seal::Timer timer(gate::kDefaultNet);
    static seal::Base base(gate::kDefaultNet);
    base.pair(p, random);
    uint8_t out[sx::kMaxPayload], opened[sx::kMaxPayload];
    size_t n;
    // It has a session with the timer before it starts again...
    seal::Timer before(gate::kDefaultNet);
    before.pair(p, random);
    n = base.hello(out, sizeof out);
    CHECK(before.open(out, n, opened, &n) == seal::Timer::Got::Answer &&
          base.open(opened, n, out, &n) == seal::Base::Got::Session);
    timer.pair(p, random);
    lora::sealed = &timer;
    // ... which then hears nothing unsealed, and asks for a hello.
    gate::Poll q;
    q.net = gate::kDefaultNet;
    q.boot = boot;
    q.cmd = gate::kCmdRaceStart;
    q.cmdSeq = ++seq;
    q.argLen = 2;
    n = gate::encodePoll(q, 0, out, sizeof out);
    CHECK(hears(out, n).empty() && !race::active() && chip.mode == Chip::kRx);
    n = base.close(out, n, opened, sizeof opened);
    std::vector<uint8_t> back = hears(opened, n);
    CHECK(!race::active() && base.open(back.data(), back.size(), out, &n) == seal::Base::Got::Ask);
    n = base.hello(out, sizeof out);
    back = hears(out, n);
    CHECK(base.open(back.data(), back.size(), out, &n) == seal::Base::Got::Session && chip.mode == Chip::kRx);
    pairedBase = &base;
    CHECK(ask().boot == boot);
    CHECK(refusal(gate::kCmdRaceStart, {0, 0}) == gate::Refusal::None && race::active());
    ask(gate::kCmdRaceStop);
    CHECK(!race::active());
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
    CHECK(lora::beginUpdate(manifest));
    run(2000);
    CHECK(refusal(gate::kCmdRaceStart, {0, 0}) == gate::Refusal::Updating && !race::active());
    CHECK(refusal(gate::kCmdRestart) == gate::Refusal::Updating);
    chip.dead = true;
    run(ota::Device::kIdleMs - 5000);
    CHECK(!normalRestarts);
    run(10000);
    CHECK(normalRestarts == 1 && !updateRestarts && !restarts);
}

int main() {
    lora::begin();
    run(1000);
    refusals();
    startsInRace();
    deafChip();
    paired();
    updateMode();
    printf("test_lora_task: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
