// The SX1281 on the shared SPI bus (CS GPIO23, BUSY 24, DIO1 25, RESET 26)
// behind the AT2401C front end (TXEN GPIO4, RXEN GPIO5). sx1281.cpp holds
// the driver and the transmit limits; this file gives it the pins and the
// bus, keeps it receiving, measures the noise floor, and carries out what a
// base station asks for (gate_link.h): race start and stop, seat settings.
// What a packet heard does, and what goes back, is timer_end.h's.
//
// Receive: LoRa at 2482 MHz (sx1281.h) with the gate link's modulation
// (lora_air.h), CR 4/5, explicit header, CRC on. The board test firmware
// used 2440 MHz and SF7 at 812 kHz, so a second board running it is not
// heard.
//
// The SPI bus is the W5500's too: each transfer is a few bytes at 8 MHz and
// takes the bus on its own (spi_device_transmit), so Ethernet never waits
// long. The chip is served from its own task, which DIO1 (RxDone) wakes, and
// every 100 ms: in the peripheral task the charger and the noise readings
// held a poll up for 100 ms and more every 2 s. Transfers use one small
// DMA-capable buffer allocated once.
//
// Firmware updates (ota_proto.h): the update commands go to the ota::Device,
// whose state each reply to one carries. In update mode (ota_esp.h) this
// task is all that runs besides the power guard: it takes the pieces, acks
// them, and runs the radio on the fast modulation the Device names; a
// worker task below it unpacks them into the other app slot.
//
// A received packet is read, and a base station's poll answered, with the
// task above the scan for those few milliseconds (as the transmit test
// does): through the scan's 1 ms lends every 10 ms the reply took over
// 100 ms, and the radio heard nothing until it was back receiving. Nothing
// else in the task waits on the scan: the noise floor is one reading at a
// time, on a wake without a packet, or while a base station polls, just
// after a reply, when the base waits for it to end before its next poll.
#include "lora.h"

#include <stdint.h>
#include <string.h>

#include <atomic>
#include <iterator>
#include <new>
#include <optional>

#include "board.h"
#include "c5lt.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "gate_link.h"
#include "keeper.h"
#include "leds.h"
#include "lora_packet.h"
#include "gps.h"
#include "ota_device.h"
#include "lap_log.h"
#include "mode_log.h"
#include "ntp.h"
#include "ota_esp.h"
#include "ota_proto.h"
#include "pair_esp.h"
#include "power.h"
#include "race.h"
#include "rest.h"
#include "rng.h"
#include "restart.h"
#include "saving.h"
#include "sx1281.h"
#include "timer_end.h"
#include "timing.h"

namespace lora {
namespace {

const char* kTag = "lora";
constexpr int64_t kNoiseEveryUs = 500000;   // one reading; the floor is the mean of kNoiseReadings
// After a radio failure: started again in a second, then twice as long
// each time it fails again soon after a start, up to a minute.
constexpr int64_t kRetryFirstUs = 1000000, kRetryMaxUs = 60 * 1000000;
constexpr int64_t kCheckEveryUs = 2000000;   // with nothing heard: whether the chip still receives
// This long without one packet, the chip is reset and set up again, whatever
// it says of itself: one said for an hour that it received and heard nothing,
// and neither setting it up again nor transmitting helped. A base station
// that uses this timer asks every 2 s, so after a packet the first two come
// sooner. One in vain costs about 10 ms of listening.
constexpr int64_t kSilentUs = 10 * 1000000, kSilentSoonUs[] = {3 * 1000000, 5 * 1000000};
constexpr int kNoiseReadings = 4;
constexpr int64_t kPolledUs = 6000000;   // a base station answered this recently is polling (idle: every 2 s)
// While a base station polls, the channel is quiet only for about 20 ms
// after this timer's reply (its kPollGapMs and the UARTs), then the next
// poll is on the air. The reading is taken 1 ms after the reply, still
// above the scan: at the task's own priority the scan held it until the
// next poll was on the air (measured: -64 dBm, the poll, against -100).
constexpr uint32_t kNoiseSettleUs = 1000;
constexpr int kTestPackets = 5;
constexpr int kTestDbm = -18;
static_assert(kTestDbm == sx::kMinTxDbm && sx::txPowerAllowed(kTestDbm), "the test sends at the lowest power");
// Replies to the base station: -10 dBm, about +12 dBm out of the
// front end and 25 mW radiated (lora_air.h).
constexpr int kLinkDbm = air::kMaxEirpDbm - air::kAntennaDbi - sx::kFrontEndGainDb;
static_assert(sx::txPowerAllowed(kLinkDbm), "inside the driver's limits");
constexpr size_t kXfer = 3 + sx::kMaxPayload;   // the longest transfer (ReadBuffer)
// The receive half starts on a word boundary too: the SPI driver copies an
// unaligned receive buffer through a DMA buffer it allocates on every
// transfer, out of the DMA memory Ethernet needs.
constexpr size_t kRxOffset = (kXfer + 3) & ~(size_t)3;

class EspHal : public sx::Hal {
public:
    spi_device_handle_t spi = nullptr;
    uint8_t* buf = nullptr;   // transmit half, then receive half at kRxOffset; DMA-capable, word aligned
    bool transfer(const uint8_t* tx, uint8_t* rx, size_t n) override {
        if (!spi || !buf || n > kXfer) return false;
        memcpy(buf, tx, n);
        spi_transaction_t t = {};
        t.length = 8 * n;
        t.tx_buffer = buf;
        t.rx_buffer = rx ? buf + kRxOffset : nullptr;
        if (spi_device_transmit(spi, &t) != ESP_OK) return false;
        if (rx) memcpy(rx, buf + kRxOffset, n);
        return true;
    }
    bool busy() override { return gpio_get_level((gpio_num_t)board::kLoraBusy); }
    bool dio1() override { return gpio_get_level((gpio_num_t)board::kLoraDio1); }
    void nreset(bool level) override { gpio_set_level((gpio_num_t)board::kLoraNrst, level); }
    void txen(bool level) override { gpio_set_level((gpio_num_t)board::kLoraTxen, level); }
    void rxen(bool level) override { gpio_set_level((gpio_num_t)board::kLoraRxen, level); }
    // Sleeps rather than spins: this task runs above the scan task.
    void delayMs(uint32_t ms) override { vTaskDelay(ms ? pdMS_TO_TICKS(ms) : 1); }
    uint32_t millis() override { return (uint32_t)(esp_timer_get_time() / 1000); }
};

EspHal hal;
sx::Radio radio(hal);
constexpr TickType_t kTick = pdMS_TO_TICKS(100);   // the task's wake without a packet

SemaphoreHandle_t lock;   // the radio: the LoRa task and the transmit test
volatile bool rxDone;     // DIO1 rose
TaskHandle_t waiter;      // the LoRa task, woken by DIO1
std::atomic<bool> watched{false};   // by the task watchdog: watch()

// Shown by /api/hw; written under lock.
struct Shown {
    bool present = false;
    const char* state = "off";
    const char* error = nullptr;
    float noise = 0;
    bool haveNoise = false;
    uint32_t packets = 0, ours = 0;
    float lastRssi = 0, lastSnr = 0;
    bool haveRssi = false;
    uint32_t gatePolls = 0;
} shown;

// The gate link. Passes come from the scan task, so the station is guarded
// by a short critical section.
portMUX_TYPE stationLock = portMUX_INITIALIZER_UNLOCKED;
gate::Station* station;
int64_t nextStartUs, nextNoiseUs, nextCheckUs, lastAnswerUs = INT64_MIN / 2;
int64_t startedUs, retryUs = kRetryFirstUs;   // the last start, and the wait after the next failure
int64_t heardUs, silentFromUs;   // the last packet, 0: none yet; and the same or the last reset, whichever is later
uint32_t silentResets;   // since the last packet
sx::Radio::State silentState;   // before the first of them
std::atomic<uint32_t> lastAnswerMs{0};   // the same for the other tasks, 0: never
bool answered;   // a poll was answered on this wake
// Updates: the Device, always there; in update mode its worker task too.
ota::Device* device;
// Who may talk to this timer. Of the LoRa task; others take the lock.
pairing::Keeper* keeper;
bool updateMode;
constexpr uint32_t kWorkerStack = 6144;   // the inflater, SHA-512 and esp_ota_write
float noiseSum;
int noiseCount;
uint16_t txSeq;
uint32_t lapRFFromMs;   // when the race of the base station's LapRF client was first told
constexpr uint32_t kLapRFToldMs = 5000;   // and how long after its start, at most

void IRAM_ATTR onDio1(void*) {
    rxDone = true;
    BaseType_t woken = pdFALSE;
    if (waiter) vTaskNotifyGiveFromISR(waiter, &woken);
    portYIELD_FROM_ISR(woken);
}

uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

// Passes no base station has had yet: a restart loses them.
unsigned unsentPasses() {
    portENTER_CRITICAL(&stationLock);
    unsigned n = station ? station->unsent() : 0;
    portEXIT_CRITICAL(&stationLock);
    return n;
}

std::atomic<bool> hasGuest{false};   // for guest()

// Of timer_end.h: a command that is neither about a pair nor an update.
bool execute(const gate::Poll& q, gate::Refusal& why) {
    using gate::Refusal;
    switch (q.cmd) {
    case gate::kCmdRaceStart: {
        uint16_t delay;
        uint8_t laps = gate::raceStartFinalLaps(q);
        if (!gate::raceStartDelay(q, &delay)) why = Refusal::BadArgs;
        else if (race::start(delay, laps != 0, laps))
            why = race::lapRFRace() ? Refusal::LapRFRace : race::active() ? Refusal::RoundOn : Refusal::BadArgs;
        break;
    }
    case gate::kCmdRaceFormat: {
        racelogic::Format f;
        if (!gate::raceFormatArgs(q, f)) why = Refusal::BadArgs;
        else if (!race::setFormat(f)) why = Refusal::RoundOn;
        break;
    }
    case gate::kCmdRaceClear:
        if (!race::clear()) why = Refusal::RoundOn;
        break;
    case gate::kCmdLapRFRace:
        if (q.argLen != 1 || q.args[0] > 2) why = Refusal::BadArgs;
        else {
            if (q.args[0] && !race::lapRFRace()) lapRFFromMs = nowMs() - kLapRFToldMs;
            race::setLinkLapRFRace(q.args[0]);
        }
        break;
    case gate::kCmdRaceStop: {
        uint32_t start;
        if (!race::stop(gate::raceStopStart(q, &start) ? &start : nullptr)) why = Refusal::AnotherRound;
        break;
    }
    case gate::kCmdSetSlot: {
        gate::SetSlot a;
        if (!gate::setSlotArgs(q, a)) {
            why = Refusal::BadArgs;
        } else if (!webui::queueSlot(a.seat, a.on, a.mhz, a.threshold, a.gain)) {
            ESP_LOGW(kTag, "gate: seat %u not set yet (busy)", a.seat + 1);
            return false;
        }
        break;
    }
    case gate::kCmdDetect:
    case gate::kCmdCalibrate: {
        detect::Change c;
        if (!gate::detectChange(q, c)) {
            why = Refusal::BadArgs;
        } else if (c.notInRace() && race::underWay()) {
            why = race::lapRFRace() ? Refusal::LapRFRace : Refusal::RoundOn;
        } else if (c.calibrate && c.step != detect::Step::Cancel && webui::detectMode() != detect::Mode::Tuned) {
            why = Refusal::NotTuned;
        } else if (!webui::queueChange(c)) {
            ESP_LOGW(kTag, "gate: pass detection not changed yet (busy)");
            return false;
        }
        break;
    }
    case gate::kCmdFind:
        if (q.argLen != 1 || q.args[0] > 1) why = Refusal::BadArgs;
        else if (q.args[0] && race::underWay()) why = race::lapRFRace() ? Refusal::LapRFRace : Refusal::RoundOn;
        else timing::findChannel(q.args[0] != 0);
        break;
    case gate::kCmdListen:
        if (q.argLen != 1 || q.args[0] > 1) why = Refusal::BadArgs;
        else if (!timing::whoFlies().works) why = Refusal::Failed;
        else timing::listen(q.args[0] != 0);
        break;
    case gate::kCmdPower: {
        hw::PowerSettings ps;
        if (!gate::powerArgs(q, ps) || !power::setSettings(ps)) why = Refusal::BadArgs;
        break;
    }
    case gate::kCmdSaving: {
        hw::SavingSettings v;
        if (!gate::savingArgs(q, v) || !saving::set(v)) why = Refusal::BadArgs;
        break;
    }
    case gate::kCmdTime: {
        laps::Record date;
        if (!gate::timeArgs(q, &date) || date.start != c5lt::bootId()) why = Refusal::BadArgs;
        else laplog::told(date);
        break;
    }
    case gate::kCmdPowerOff:
        if (!power::turnOff()) why = Refusal::NotOnBattery;
        break;
    case gate::kCmdRestart:
        if (unsentPasses()) why = Refusal::PassesWaiting;
        else if (c5lt::restartSoon())
            why = race::active() ? Refusal::RoundOn : eth::updating() ? Refusal::Updating : Refusal::Failed;
        break;
    case gate::kCmdGetSlots:   // the reply answers these
    case gate::kCmdGetRace:
    case gate::kCmdGetDetect:
    case gate::kCmdGetFind:
    case gate::kCmdGetHeard:
    case gate::kCmdGetOlder:
        break;
    default: why = Refusal::Unknown;
    }
    return true;
}

const sx::Packet* heard;   // the packet being answered
// Once for each poll answered.
gate::State gateState() {
    if (!shown.gatePolls++) ESP_LOGW(kTag, "gate: base station heard at %.0f dBm", heard->rssiDbm);
    // s.goesNear stays false: a radio that had been at the faster speed heard
    // nothing more until it was reset. true once resetSilent() is proven.
    gate::State s;
    int64_t nowUs = esp_timer_get_time(), utcUs;
    s.nowMs = (uint32_t)(nowUs / 1000);
    race::snapshot(&s.race, &s.raceStartMs);
    int64_t utcMs;
    uint32_t errorMs;
    if (gps::toUtcUs(nowUs - nowUs % 1000, &utcUs) && utcUs > 0) s.utcMs = (uint64_t)(utcUs / 1000);
    // As good as the base station takes it for: older, and it is left out.
    else if (ntp::utc(nowUs - nowUs % 1000, &utcMs, &errorMs) && errorMs <= gate::kNtpErrorMs)
        s.utcMs = (uint64_t)utcMs, s.utcNtp = true;
    static race::View session;   // this task only
    race::view(session);
    s.session.state = session.state;
    s.session.format = session.format;
    s.session.nextMs = session.nextMs;
    s.session.count = session.count;
    s.session.rounds = session.rounds;
    s.session.changes = session.changes;
    s.session.id = session.id;
    s.pollRssi = (int8_t)(heard->rssiDbm < -128 ? -128 : heard->rssiDbm > 0 ? 0 : heard->rssiDbm);
    float q = heard->snrDb * 4;
    s.pollSnrQ = (int8_t)(q < -128 ? -128 : q > 127 ? 127 : q);
    s.pollsHeard = (uint8_t)shown.gatePolls;
    s.countsBad = true;
    s.badCrc = (uint8_t)radio.crcErrors(), s.badHeader = (uint8_t)radio.headerErrors();
    power::snapshot(s.power);
    s.saving = saving::get();
    s.resting = rest::active();
    // Known once the scan has started; with no seat on, only a fault is.
    if (timing::receiverStopped()) s.receiverStopped.set(true);
    else if (timing::scanning()) s.receiverStopped.set(false);
    if (device) s.ota = device->info();
    if (updateMode) return s;   // no race, GPS or seats run
    hw::Gps g;
    gps::snapshot(g);
    s.gps = hw::brief(g);
    laprf::SeatInfo seats[laprf::kSeats];
    static_assert(laprf::kSeats == gate::kSeats, "one seat count");
    bool current = false;
    bool have = webui::seatSnapshot(seats, &current);
    s.slotsCurrent = have && current;
    if (have) {
        for (unsigned i = 0; i < gate::kSeats; ++i) {
            s.levels[i] = seats[i].rssi;
            s.slots[i].on = seats[i].enabled;
            s.slots[i].mhz = seats[i].frequency;
            float t = seats[i].threshold;
            s.slots[i].threshold = (uint16_t)(t < 0 ? 0 : t > 4096 ? 4096 : t);
            if (seats[i].enabled) s.seatsOn |= (uint8_t)(1u << i);
        }
    }
    s.find = timing::channelFound();
    s.heard = timing::whoFlies();
    static detect::SeatView views[gate::kSeats];   // this task only
    bool detectCurrent = false;
    detect::Common common;
    if (webui::detectSnapshot(&common, views, &detectCurrent) && detectCurrent) {
        s.detectCurrent = true;
        s.detect = gate::packDetect(common, views);
    }
    return s;
}

// GPIO4 and GPIO5 are JTAG pins after reset, so the pad is switched to plain
// GPIO. The level is set first so an output never starts high.
void pin(int num, gpio_mode_t mode, int level = 0) {
    if (mode == GPIO_MODE_OUTPUT) gpio_set_level((gpio_num_t)num, level);
    esp_rom_gpio_pad_select_gpio(num);
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << num;
    cfg.mode = mode;
    cfg.intr_type = num == board::kLoraDio1 ? GPIO_INTR_POSEDGE : GPIO_INTR_DISABLE;
    gpio_config(&cfg);
    if (mode == GPIO_MODE_OUTPUT) gpio_set_level((gpio_num_t)num, level);
}

// The radio's pins. The front end is off then, and the chip out of reset.
void setPins() {
    pin(board::kLoraTxen, GPIO_MODE_OUTPUT);
    pin(board::kLoraRxen, GPIO_MODE_OUTPUT);
    pin(board::kLoraNrst, GPIO_MODE_OUTPUT, 1);
    pin(board::kLoraBusy, GPIO_MODE_INPUT);
    pin(board::kLoraDio1, GPIO_MODE_INPUT);
}

void failed(const char* what) {
    const char* why = radio.error();
    if (shown.error != why) ESP_LOGE(kTag, "%s: %s", what, why);
    radio.powerDown();
    // A radio that had been working long is started again soon.
    int64_t nowUs = esp_timer_get_time();
    if (nowUs - startedUs > kRetryMaxUs) retryUs = kRetryFirstUs;
    nextStartUs = nowUs + retryUs;
    retryUs = retryUs * 2 > kRetryMaxUs ? kRetryMaxUs : retryUs * 2;
    shown.state = "error";
    shown.error = why;
    shown.haveNoise = false;
}

// Chip up and receiving, or an error and a retry later.
void start(int64_t nowUs) {
    startedUs = nowUs;
    bool ok = radio.begin();
    uint16_t v = radio.firmwareVersion();
    shown.present = ok || (v != 0 && v != 0xFFFF);
    if (!ok) return failed("SX1281 start");
    if (!radio.startReceive(true)) return failed("SX1281 receive");
    if (strcmp(shown.state, "rx")) ESP_LOGW(kTag, "SX1281 firmware 0x%04X receiving at %lu kHz", v, (unsigned long)radio.khz());
    shown.state = "rx";
    shown.error = nullptr;
    silentFromUs = nowUs;
    nextNoiseUs = nowUs;
    nextCheckUs = nowUs + kCheckEveryUs;
    noiseSum = 0;
    noiseCount = 0;
}

// How long nothing is heard, or since the last reset for it, before the next.
int64_t silentUs() {
    return heardUs && silentResets < std::size(kSilentSoonUs) ? kSilentSoonUs[silentResets] : kSilentUs;
}

// Nothing heard for silentUs(): the chip is reset, and its pins set up as at
// boot, for a dead DIO1 looks the same. Said once for each silence that is no
// pause of a base station with several timers, with what the chip said before
// the first reset, and again when something is heard after it.
void resetSilent(int64_t nowUs) {
    if (heardUs && !silentResets && !radio.state(&silentState)) return failed("SX1281 state");
    if (heardUs && ++silentResets == std::size(kSilentSoonUs)) {
        const sx::Radio::State& s = silentState;
        ESP_LOGW(kTag, "nothing heard for %d s: SX1281 reset twice; before that status 0x%02X, irq 0x%04X, 0x925 0x%02X, 0x93C 0x%02X, sync 0x%04X",
                 (int)((nowUs - heardUs) / 1000000), s.status, s.irq, s.sfConfig, s.freqCorrection, s.syncWord);
    }
    setPins();
    const int64_t since = startedUs;
    start(nowUs);
    if (radio.ready()) startedUs = since;   // no failure: the wait after the next one starts from the first
}

// One packet to the base station, then receiving again.
void send(const uint8_t* out, size_t n) {
    sx::TxResult tx;
    radio.arm();
    if (!n || !radio.transmit(out, n, kLinkDbm, tx)) {
        failed("SX1281 transmit");
    } else {
        if (!radio.startReceive(true)) failed("SX1281 receive");
    }
    rxDone = false;
}

// The rest of the timer, for its end of the link (timer_end.h).
class Rest : public TimerEnd::Rest {
public:
    bool execute(const gate::Poll& q, gate::Refusal& why) override { return lora::execute(q, why); }
    gate::State state() override { return gateState(); }
    bool racing() override { return race::active(); }
    uint8_t round() override {
        uint8_t round;
        uint32_t since;
        race::snapshot(&round, &since);
        return round;
    }
    void stopRound() override { race::stop(nullptr); }
    bool guest(bool on) override { return timing::guest(on); }
    bool raceFrom(uint32_t* ms) override {
        uint8_t round;
        race::snapshot(&round, ms);
        if (round != gate::kRaceStopped) return true;
        *ms = lapRFFromMs;
        return race::lapRFRace();
    }
    bool dark() override { return !leds::canShow(); }
    uint8_t badCrc() override { return (uint8_t)radio.crcErrors(); }
    bool savesLaps() override { return laplog::works(); }
    laps::Place newestSaved() override { return laplog::newest(); }
    bool savedPage(laps::Place before, gate::SavedPage* out) override { return laplog::page(before, out); }
    void clearSaved(laps::Place upTo) override { laplog::clear(upTo); }
    bool savesModes() override { return modelog::works(); }
    bool modesPage(laps::Place before, gate::SavedPage* out) override { return modelog::page(before, out); }
    void updateComes() override { leds::setUpdating(true); }
    void note(const char* text) override { ESP_LOGW(kTag, "%s", text); }
    void guard(bool on) override {
        if (on) {
            portENTER_CRITICAL(&stationLock);
        } else {
            portEXIT_CRITICAL(&stationLock);
        }
    }
} theRest;
std::optional<TimerEnd> timerEnd;

// The radio on the modulation wanted: the link's own, the faster one near the
// base station, or an update's while pieces come. Between packets only, after
// any reply.
void followModulation() {
    if (!radio.ready()) return;
    air::Modulation m = air::kModulation;
    if (timerEnd->near(nowMs())) m = air::kNear;
    device->fast(&m);
    if (radio.modulation() == m) return;
    ESP_LOGW(kTag, "SF%u at %lu kHz", m.sf, (unsigned long)(m.bwHz / 1000));
    if (!radio.setModulation(m) || !radio.startReceive(true)) failed("SX1281 modulation");
}

// What the lights show of pairing, whenever it changes.
void showPairing() {
    using pairing::Colour;
    using pairing::Keeper;
    static_assert(pairing::kColours == sig::kRowColours && (int)Colour::Red == (int)sig::RowColour::Red &&
                      (int)Colour::Yellow == (int)sig::RowColour::Yellow && (int)Colour::Blue == (int)sig::RowColour::Blue &&
                      (int)Colour::White == (int)sig::RowColour::White,
                  "the lights show the colours that the page names");
    static Keeper::Look shownLook = Keeper::Look::None;
    static pairing::Row shownRow;
    const Keeper::Look look = keeper->look(nowMs());
    const pairing::Row row = keeper->row();
    if (look == shownLook && (look != Keeper::Look::Row || row == shownRow)) return;
    shownLook = look, shownRow = row;
    sig::Pairing p = sig::Pairing::None;
    switch (look) {
    case Keeper::Look::None: break;
    case Keeper::Look::Row: p = sig::Pairing::Row; break;
    case Keeper::Look::Tried: p = sig::Pairing::Tried; break;
    }
    sig::RowColour colours[sig::kRowColours];
    for (int i = 0; i < sig::kRowColours; ++i) colours[i] = (sig::RowColour)row.at[i];
    leds::setPairing(p, colours);
}

// An answer of pairing that is due, and the channel this timer belongs on.
void followPairing() {
    hasGuest = keeper->guest();
    showPairing();
    if (!radio.ready()) return;
    uint8_t out[sx::kMaxPayload];
    const size_t n = keeper->send(nowMs(), out, sizeof out);
    if (n) send(out, n);
    if (keeper->waits() || !radio.ready()) return;
    const uint32_t khz = pairing::khz(timerEnd->channel(nowMs()));
    if (khz == radio.khz()) return;
    if (!keeper->guest()) ESP_LOGW(kTag, "now at %lu kHz", (unsigned long)khz);   // else every few seconds
    radio.setKhz(khz);
    if (!radio.startReceive(true)) failed("SX1281 channel");
}

void receive() {
    for (int i = 0; i < 4; ++i) {   // a few at most per poll
        sx::Packet p;
        int got = radio.pollReceive(p);
        if (got < 0) return failed("SX1281 receive");
        if (!got) return;
        ++shown.packets;
        const int64_t atUs = esp_timer_get_time();
        if (silentResets >= std::size(kSilentSoonUs)) ESP_LOGW(kTag, "heard again after %lld s and %lu resets", (long long)((atUs - heardUs) / 1000000), (unsigned long)silentResets);
        silentResets = 0;
        heardUs = silentFromUs = atUs;
        shown.lastRssi = p.rssiDbm;
        shown.lastSnr = p.snrDb;
        shown.haveRssi = true;
        heard = &p;
        uint8_t out[sx::kMaxPayload];
        const TimerEnd::Heard h = timerEnd->hears(p.data, p.len, out, nowMs());
        shown.ours += h.ours;
        if (!h.n) continue;
        send(out, h.n);
        answered = true;
        if (h.poll) lastAnswerUs = esp_timer_get_time(), lastAnswerMs = nowMs() | 1;
        return;   // receiving again after it
    }
}

void measureNoise() {
    float v;
    if (!radio.rssi(&v)) return failed("SX1281 RSSI");
    noiseSum += v;
    if (++noiseCount < kNoiseReadings) return;
    shown.noise = noiseSum / kNoiseReadings;
    shown.haveNoise = true;
    noiseSum = 0;
    noiseCount = 0;
}

void poll(int64_t nowUs) {
    if (xSemaphoreTake(lock, 0) != pdTRUE) return;   // a transmit test is running
    if (!radio.ready()) {
        if (nowUs >= nextStartUs) start(nowUs);
    } else {
        bool heard = rxDone || hal.dio1();
        if (heard) {
            rxDone = false;
            nextCheckUs = nowUs + kCheckEveryUs;
            // Above the scan while a packet is read and answered (top of file).
            UBaseType_t prio = uxTaskPriorityGet(nullptr);
            vTaskPrioritySet(nullptr, c5lt::kScanPriority + 1);
            answered = false;
            receive();
            otaesp::restartIfAsked();   // the reply that said so is on the air
            bool slow = radio.modulation() == air::kModulation;
            followModulation();
            if (answered && slow && radio.ready() && nowUs >= nextNoiseUs) {   // kNoiseSettleUs
                esp_rom_delay_us(kNoiseSettleUs);
                nextNoiseUs = nowUs + kNoiseEveryUs;
                measureNoise();
            }
            vTaskPrioritySet(nullptr, prio);
        }
        if (radio.ready() && nowUs >= nextCheckUs) {
            nextCheckUs = nowUs + kCheckEveryUs;
            if (!radio.receiving()) failed("SX1281 receive");
        }
        if (radio.ready() && nowUs - silentFromUs >= silentUs() && !keeper->waits()) resetSilent(nowUs);
        // Not right after a packet heard: readings then came out several dB
        // above the floor. While a base station polls, only after the reply.
        bool polled = nowUs - lastAnswerUs < kPolledUs;
        bool slow = radio.modulation() == air::kModulation;
        if (radio.ready() && nowUs >= nextNoiseUs && !polled && !heard && slow) {
            nextNoiseUs = nowUs + kNoiseEveryUs;
            measureNoise();
        }
        answered = false;
    }
    // Also with no radio: update mode ends by itself after a while.
    device->tick(nowMs());
    otaesp::restartIfAsked();
    followModulation();
    followPairing();
    xSemaphoreGive(lock);
    // Only after a whole round with the lock: a transfer that never ends
    // (the driver waits for ever) or a task that keeps the radio would
    // leave the timer silent until its power is cut.
    if (watched) esp_task_wdt_reset();
}

// The LoRa task: the radio served on a packet and every kTick.
void task(void*) {
    for (;;) {
        poll(esp_timer_get_time());
        ulTaskNotifyTake(pdTRUE, keeper->waits() ? 1 : kTick);   // an answer of pairing has its time
    }
}

// Update mode: the slow work of the update (ota_device.h), one step at a
// time, below the LoRa task so a piece is never kept waiting.
void workerTask(void*) {
    for (;;) {
        bool more = device->work();
        leds::updateTick();
        vTaskDelay(more ? 1 : pdMS_TO_TICKS(10));
    }
}

ota::Device& theDevice() {
    static ota::Device d(otaesp::platform(unsentPasses), ota::kPublicKey);
    return d;
}

// The pins, the bus and the task.
bool setUp() {
    lock = xSemaphoreCreateMutex();
    static gate::Station st(gate::kDefaultNet, c5lt::bootId());
    station = &st;
    static pairesp::Store store;
    pairing::Keeper* kept = new (std::nothrow) pairing::Keeper(pairesp::timerId(), gate::kDefaultNet, rng::fill, store);
    if (!kept) {
        ESP_LOGE(kTag, "no memory: LoRa off");
        return false;
    }
    {
        pairesp::Store::Loaded owner;
        store.load(owner);
        kept->begin(owner.stored());
    }
    if (kept->is() == pairing::Keeper::Is::Damaged) ESP_LOGE(kTag, "the stored pair cannot be read: closed until it is removed on the timer's page");
    keeper = kept;
    timerEnd.emplace(st, *kept, *device, theRest);
    hal.buf = (uint8_t*)heap_caps_aligned_alloc(4, kRxOffset + kXfer, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!lock || !hal.buf) {
        ESP_LOGE(kTag, "no memory: LoRa off");
        return false;
    }
    setPins();   // c5lt::safePins() had the front end off at boot already
    gpio_isr_handler_add((gpio_num_t)board::kLoraDio1, onDio1, nullptr);
    spi_device_interface_config_t dev = {};
    dev.mode = 0;
    dev.clock_speed_hz = 8 * 1000 * 1000;
    dev.spics_io_num = board::kLoraNss;
    dev.queue_size = 1;
    if (spi_bus_add_device(SPI2_HOST, &dev, &hal.spi) != ESP_OK) {
        ESP_LOGE(kTag, "SPI device failed: LoRa off");
        hal.spi = nullptr;
        shown.state = "error";
        shown.error = "SPI device failed";
        return false;
    }
    // Room for packets up to sx::kMaxPayload on the stack (a poll, its reply
    // and an update's piece and ack) besides the log calls. Measured on a
    // chip: 5,312 bytes used at most, and a third on top of that.
    if (xTaskCreate(task, "lora", 7168, nullptr, c5lt::kTaskPriority, &waiter) != pdPASS) {
        ESP_LOGE(kTag, "no memory for the LoRa task: LoRa off");
        shown.state = "error";
        shown.error = "no memory";
        return false;
    }
    return true;
}

}  // namespace

void begin() {
    device = &theDevice();
    setUp();
}

void watch() {
    // Not when setUp() failed: then there is no task.
    if (waiter && esp_task_wdt_add(waiter) == ESP_OK) watched = true;
    else ESP_LOGE(kTag, "the LoRa task is not watched");
}

bool beginUpdate(const uint8_t* manifest) {
    ota::Device& d = theDevice();
    if (!d.startUpdate(manifest, nowMs())) {
        ESP_LOGE(kTag, "update: the kept manifest does not check: a normal start");
        return false;
    }
    device = &d;
    updateMode = true;
    // However update mode ends, a crash included, the next start is a normal
    // one: the manifest is gone, and safe mode would leave the timer without LoRa.
    c5lt::markGood();
    if (!setUp()) esp_restart();   // nothing else would end update mode
    if (xTaskCreate(workerTask, "update", kWorkerStack, nullptr, c5lt::kTaskPriority - 1, nullptr) != pdPASS) {
        ESP_LOGE(kTag, "update: no memory for the worker task: a normal start");
        esp_restart();   // the LoRa task alone would wait two minutes for it
    }
    watch();
    ESP_LOGW(kTag, "update mode: waiting for the base station");
    return true;
}

void snapshot(hw::Lora& out) {
    out = hw::Lora();
    if (!lock) {
        out.state = "error";
        out.error = "no memory";
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    out.present = shown.present;
    out.state = shown.state;
    out.error = shown.error;
    if (shown.haveNoise) out.noiseDbm.set(shown.noise);
    out.rxPackets = shown.packets;
    out.badPackets = radio.badPackets();
    out.freqMhz = (int)((radio.khz() + 500) / 1000);
    if (shown.haveRssi) out.lastRssiDbm.set(shown.lastRssi), out.lastSnrDb.set(shown.lastSnr);
    out.gatePolls = shown.gatePolls;
    xSemaphoreGive(lock);
}

bool paired(Paired& out) {
    out = Paired();
    if (!lock || !keeper) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    out.is = keeper->is();
    out.look = keeper->look(nowMs());
    out.row = keeper->row();
    out.id = keeper->id();
    out.guest = keeper->guest(), out.made = keeper->made();
    snprintf(out.owner, sizeof out.owner, "%s", keeper->owner());
    snprintf(out.guestName, sizeof out.guestName, "%s", keeper->guestName());
    out.rowLeftMs = keeper->rowLeftMs(nowMs());
    out.khz = radio.khz();
    xSemaphoreGive(lock);
    return true;
}

const char* removeOwner() {
    if (!lock || !keeper) return "LoRa not running";
    if (race::active()) return "a round is on";
    xSemaphoreTake(lock, portMAX_DELAY);
    const char* why = keeper->is() == pairing::Keeper::Is::Unowned ? "it has no owner" : keeper->remove() ? nullptr : "the storage does not take it";
    xSemaphoreGive(lock);
    return why;
}

TxTest txTest() {
    TxTest r;
    if (!lock || !hal.spi) {
        r.error = "LoRa not running";
        return r;
    }
    if (xSemaphoreTake(lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
        r.error = "radio busy";
        return r;
    }
    int64_t now = esp_timer_get_time();
    if (!radio.ready()) start(now);
    if (!radio.ready()) {
        r.error = radio.error();
    } else {
        shown.state = "tx";
        static const char kBody[] = "C5LT TX TEST";
        for (int i = 0; i < kTestPackets; ++i) {
            uint8_t pkt[sx::kMaxPayload];
            size_t n = lorapkt::encode(lorapkt::kTypeTest, txSeq++, (const uint8_t*)kBody, sizeof kBody - 1, pkt, sizeof pkt);
            sx::TxResult tx;
            // The web server that calls this runs below the scan; above it for
            // the packet, so the amplifier goes off right after TxDone instead
            // of waiting for the scan to lend the CPU.
            UBaseType_t prio = uxTaskPriorityGet(nullptr);
            vTaskPrioritySet(nullptr, c5lt::kScanPriority + 1);
            radio.arm();
            bool ok = radio.transmit(pkt, n, kTestDbm, tx);
            vTaskPrioritySet(nullptr, prio);
            r.sent += ok;
            r.txDone += tx.txDone;
            if (!ok) {
                r.error = radio.error();
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        ESP_LOGW(kTag, "transmit test: %d of %d packets sent at %d dBm%s%s", r.sent, kTestPackets, kTestDbm,
                 r.error ? ": " : "", r.error ? r.error : "");
        r.ok = r.sent == kTestPackets && r.txDone == kTestPackets;
        if (r.ok && !radio.startReceive(true)) failed("SX1281 receive");
        else if (!r.ok) failed("SX1281 transmit");
        else shown.state = "rx";
        rxDone = false;
        nextStartUs = now;   // after a failure, start again at the next poll
    }
    xSemaphoreGive(lock);
    return r;
}

void pass(uint8_t slot0Based, uint64_t peakMonoUs, uint16_t peak, uint16_t mhz) {
    if (!station) return;
    portENTER_CRITICAL(&stationLock);
    station->addPass(slot0Based, (uint32_t)(peakMonoUs / 1000), peak, mhz);
    portEXIT_CRITICAL(&stationLock);
}

uint16_t nextPass() {
    if (!station) return 1;
    portENTER_CRITICAL(&stationLock);
    const uint16_t next = station->next();
    portEXIT_CRITICAL(&stationLock);
    return next;
}

bool keptPass(uint16_t id, gate::Pass* out) {
    if (!station) return false;
    portENTER_CRITICAL(&stationLock);
    const gate::Pass* p = station->kept(id);
    if (p) *out = *p;
    portEXIT_CRITICAL(&stationLock);
    return p;
}

bool heardWithin(uint32_t ms) {
    const uint32_t at = lastAnswerMs;
    return at && nowMs() - at + 1 <= ms;   // | 1 may put it a millisecond ahead
}

bool guest() { return hasGuest; }

}  // namespace lora
