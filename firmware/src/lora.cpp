// The SX1281 on the shared SPI bus (CS GPIO23, BUSY 24, DIO1 25, RESET 26)
// behind the AT2401C front end (TXEN GPIO4, RXEN GPIO5). sx1281.cpp holds
// the driver and the transmit limits; this file gives it the pins and the
// bus, keeps it receiving, measures the noise floor, and answers a base
// station's polls (gate_link.h): passes, race start and stop, seat settings.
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

#include <new>

#include "board.h"
#include "c5lt.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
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
#include "timing.h"

namespace lora {
namespace {

const char* kTag = "lora";
constexpr int64_t kNoiseEveryUs = 500000;   // one reading; the floor is the mean of kNoiseReadings
// After a radio failure: started again in a second, then twice as long
// each time it fails again soon after a start, up to a minute.
constexpr int64_t kRetryFirstUs = 1000000, kRetryMaxUs = 60 * 1000000;
constexpr int64_t kCheckEveryUs = 2000000;   // with nothing heard: whether the chip still receives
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
bool answered;   // a poll was answered on this wake
// Updates: the Device, always there; in update mode its worker task too.
ota::Device* device;
// Who may talk to this timer. Of the LoRa task; others take the lock.
pairing::Keeper* keeper;
bool dark;   // the lights have no power
constexpr uint32_t kPowerMs = 500;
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

// The command of a poll. False if it could not be carried out now (the base
// sends it again); else done, or refused for the reason in why.
bool execute(const gate::Poll& q, gate::Refusal& why) {
    using gate::Refusal;
    why = Refusal::None;
    // Not refused, which counts as done: the base station then forgets the
    // pair. It gives up and says so.
    if (updateMode && q.cmd == gate::kCmdUnpair) return false;
    if (keeper->lent() && gate::otaCmd(q.cmd) && q.cmd != gate::kCmdOtaInfo && q.cmd != gate::kCmdOtaConfirm) {
        why = Refusal::Borrowed;
        return true;
    }
    // Nothing else runs in update mode; the reads are answered by the reply.
    if (updateMode && !gate::otaCmd(q.cmd) && q.cmd != gate::kCmdGetSlots && q.cmd != gate::kCmdGetRace &&
        q.cmd != gate::kCmdGetDetect) {
        why = Refusal::Updating;
        return true;
    }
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
    case gate::kCmdPowerOff:
        if (!power::turnOff()) why = Refusal::NotOnBattery;
        break;
    case gate::kCmdUnpair:
        // Not refused either; and done once the storage has it.
        if (race::active()) return false;
        if (keeper->leave(nowMs())) break;
        ESP_LOGE(kTag, "the pair could not be forgotten");
        return false;
    case gate::kCmdTake:   // done before the poll came here, if there was anybody (receive())
        break;
    case gate::kCmdOwner: {
        char name[pairing::kOwnerBytes + 1] = "";
        if (q.argLen <= pairing::kOwnerBytes) memcpy(name, q.args, q.argLen);
        if (q.argLen > pairing::kOwnerBytes || !pairing::goodName(name)) why = Refusal::BadArgs;
        else if (!keeper->setName(name)) why = Refusal::Failed;
        break;
    }
    case gate::kCmdRestart:
        if (unsentPasses()) why = Refusal::PassesWaiting;
        else if (c5lt::restartSoon())
            why = race::active() ? Refusal::RoundOn : eth::updating() ? Refusal::Updating : Refusal::Failed;
        break;
    case gate::kCmdGetSlots:   // the reply answers these
    case gate::kCmdGetRace:
    case gate::kCmdGetDetect:
    case gate::kCmdGetFind:
        break;
    default:
        if (!gate::otaCmd(q.cmd)) {
            why = Refusal::Unknown;
        } else if (device) {
            device->command(q.cmd, q.args, q.argLen, nowMs());
            if (q.cmd == gate::kCmdOtaBegin && device->info().state == ota::State::Restarting)
                leds::setUpdating(true);
        }
        break;
    }
    return true;
}

gate::State gateState(const sx::Packet& poll) {
    gate::State s;
    int64_t nowUs = esp_timer_get_time(), utcUs;
    s.nowMs = (uint32_t)(nowUs / 1000);
    race::snapshot(&s.race, &s.raceStartMs);
    int64_t utcMs;
    uint32_t errorMs;
    if (gps::toUtcUs((int64_t)s.nowMs * 1000, &utcUs) && utcUs > 0) s.utcMs = (uint64_t)(utcUs / 1000);
    // As good as the base station takes it for: older, and it is left out.
    else if (ntp::utc((int64_t)s.nowMs * 1000, &utcMs, &errorMs) && errorMs <= gate::kNtpErrorMs)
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
    s.pollRssi = (int8_t)(poll.rssiDbm < -128 ? -128 : poll.rssiDbm > 0 ? 0 : poll.rssiDbm);
    float q = poll.snrDb * 4;
    s.pollSnrQ = (int8_t)(q < -128 ? -128 : q > 127 ? 127 : q);
    s.pollsHeard = (uint8_t)shown.gatePolls;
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
    nextNoiseUs = nowUs;
    nextCheckUs = nowUs + kCheckEveryUs;
    noiseSum = 0;
    noiseCount = 0;
}

#if C5LT_LORA_TX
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

// The same for a reply or an ack, sealed if this timer is paired.
void answerWith(uint8_t* out, size_t n) {
    uint8_t air[sx::kMaxPayload];
    n = keeper->close(out, n, air, sizeof air);
    if (n) send(air, n);
}
#endif

// While the timer is lent, a poll of its owner's: they take it back, and it is
// a poll like any other then, or hear who has it. True if it is answered.
bool lent(const lorapkt::Packet& d) {
    gate::Poll q;
    if (!gate::decodePoll(d, q) || q.net != station->net()) return true;
    if (q.cmd == gate::kCmdTake && keeper->takeBack()) {
        ESP_LOGW(kTag, "taken back by its owner");
        return false;
    }
#if C5LT_LORA_TX
    uint8_t out[sx::kMaxPayload], round;
    uint32_t since;
    race::snapshot(&round, &since);
    answerWith(out, gate::encodeLent(q.net, station->boot(), round, keeper->borrower(), txSeq++, out, sizeof out));
#endif
    lastAnswerUs = esp_timer_get_time();
    answered = true;
    return true;
}

// A poll for this timer: its command carried out once, and the reply sent.
// True if it was one.
bool answer(const sx::Packet& p, const lorapkt::Packet& d) {
    gate::Poll q;
    if (!gate::decodePoll(d, q) || q.net != station->net()) return false;
    if (!shown.gatePolls++) ESP_LOGW(kTag, "gate: base station heard at %.0f dBm", p.rssiDbm);
    uint8_t round;
    uint32_t raceFromMs;
    race::snapshot(&round, &raceFromMs);
    bool racing = round != gate::kRaceStopped;
    if (!racing && race::lapRFRace()) racing = true, raceFromMs = lapRFFromMs;
    portENTER_CRITICAL(&stationLock);
    bool fresh = station->accept(q, racing ? &raceFromMs : nullptr);
    portEXIT_CRITICAL(&stationLock);
    gate::Refusal why = gate::Refusal::None;
    bool carried = fresh && execute(q, why);
    if (why != gate::Refusal::None) ESP_LOGW(kTag, "gate: command %u refused: %s", q.cmd, gate::refusalText(why));
    gate::State s = gateState(p);
    // A seat request waits until the scan has applied the changes queued
    // before it, a race request until its reply can go out, and a seat
    // change until it can be queued: not done yet, so the base sends it again.
    if (carried) {
        portENTER_CRITICAL(&stationLock);
        if (station->answers(q, s)) station->done(q);
        if (why != gate::Refusal::None) station->refuse(q, why);
        portEXIT_CRITICAL(&stationLock);
    }
#if C5LT_LORA_TX
    uint8_t out[sx::kMaxPayload];
    portENTER_CRITICAL(&stationLock);
    size_t n = station->reply(q, s, txSeq++, out, sizeof out);
    portEXIT_CRITICAL(&stationLock);
    answerWith(out, n);
#endif
    lastAnswerUs = esp_timer_get_time();
    answered = true;
    return true;
}

// An update's piece or ack request for this timer: the ack sent when due.
// True if it was one.
bool update(const lorapkt::Packet& d) {
    ota::Data piece;
    uint16_t net, boot;
    bool due;
    // A paired timer's pieces have no tag (seal.h), so anybody can send one:
    // it gets no ack, and the update does not wait longer for it.
    const bool trusted = !keeper->paired();
    if (ota::decodeData(d, piece)) {
        if (piece.net != station->net() || piece.boot != station->boot()) return true;
        due = device->piece(piece, trusted, nowMs()) && trusted;
    } else if (ota::decodeAckReq(d, &net, &boot)) {
        if (net != station->net() || boot != station->boot()) return true;
        device->ackRequested(nowMs());
        due = true;
    } else {
        return false;
    }
#if C5LT_LORA_TX
    if (due) {
        uint8_t out[sx::kMaxPayload];
        ota::Ack a = device->ack(station->net(), station->boot());
        a.badCrc = (uint8_t)radio.crcErrors();   // since the start: update mode's
        answerWith(out, ota::encodeAck(a, txSeq++, out, sizeof out));
    }
#endif
    answered = due;
    return true;
}

// The radio on the modulation the update wants: the link's own, or the fast
// one while pieces come. Between packets only, after any reply.
void followUpdate() {
    if (!radio.ready()) return;
    air::Modulation m = air::kModulation;
    device->fast(&m);
    if (radio.modulation() == m) return;
    ESP_LOGW(kTag, "update: SF%u at %lu kHz", m.sf, (unsigned long)(m.bwHz / 1000));
    if (!radio.setModulation(m) || !radio.startReceive(true)) failed("SX1281 modulation");
}

// What speaks against pairing now.
pairing::No against() {
    if (updateMode || device->onTrial()) return pairing::No::Trial;
    if (race::active()) return pairing::No::Round;
    return dark ? pairing::No::Dark : pairing::No::None;
}

// Where the power comes from, read now and then.
void followPower() {
    static uint32_t atMs = 0 - kPowerMs;
    if (nowMs() - atMs < kPowerMs) return;
    atMs = nowMs();
    hw::Power p;
    power::snapshot(p);
    dark = p.source == hw::Source::Battery;
}

// An answer of pairing that is due, and the channel this timer belongs on.
void followPairing() {
    followPower();
    if (!radio.ready()) return;
#if C5LT_LORA_TX
    uint8_t out[sx::kMaxPayload];
    const size_t n = keeper->send(nowMs(), out, sizeof out);
    if (n) send(out, n);
#endif
    if (keeper->waits() || !radio.ready()) return;
    const uint32_t khz = pairing::khz(keeper->channel(updateMode || device->onTrial(), nowMs()));
    if (khz == radio.khz()) return;
    if (!keeper->lent()) ESP_LOGW(kTag, "now at %lu kHz", (unsigned long)khz);   // else every few seconds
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
        shown.lastRssi = p.rssiDbm;
        shown.lastSnr = p.snrDb;
        shown.haveRssi = true;
        uint8_t plain[sx::kMaxPayload];
        size_t n;
        const pairing::Keeper::Got what = keeper->open(p.data, p.len, plain, &n, against(), updateMode, nowMs());
#if C5LT_LORA_TX
        if (what == pairing::Keeper::Got::Send) {
            send(plain, n);
            answered = true;
            lastAnswerUs = esp_timer_get_time();
            return;   // receiving again after it
        }
#endif
        lorapkt::Packet d;
        if (what == pairing::Keeper::Got::Nothing || !lorapkt::decode(plain, n, d)) {
            portENTER_CRITICAL(&stationLock);
            station->overhear(p.data, p.len, nowMs());
            portEXIT_CRITICAL(&stationLock);
            continue;
        }
        ++shown.ours;
        if (what == pairing::Keeper::Got::Call && lent(d)) {
            if (answered) return;   // receiving again after the reply
            continue;
        }
        if (update(d)) {
            if (answered) return;   // receiving again after the ack
            continue;
        }
        if (answer(p, d)) return;   // receiving again after the reply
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
            followUpdate();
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
    followUpdate();
    followPairing();
    xSemaphoreGive(lock);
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
        pairesp::Store::Loaded owner, borrower;
        store.load(pairing::Slot::Owner, owner);
        store.load(pairing::Slot::Borrower, borrower);
        kept->begin(owner.stored(), borrower.stored());
    }
    if (kept->is() == pairing::Keeper::Is::Damaged) ESP_LOGE(kTag, "the stored pair cannot be read: closed until it is removed on the timer's page");
    keeper = kept;
    hal.buf = (uint8_t*)heap_caps_aligned_alloc(4, kRxOffset + kXfer, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!lock || !hal.buf) {
        ESP_LOGE(kTag, "no memory: LoRa off");
        return false;
    }
    // Front end off first; c5lt::safePins() did so at boot already.
    pin(board::kLoraTxen, GPIO_MODE_OUTPUT);
    pin(board::kLoraRxen, GPIO_MODE_OUTPUT);
    pin(board::kLoraNrst, GPIO_MODE_OUTPUT, 1);
    pin(board::kLoraBusy, GPIO_MODE_INPUT);
    pin(board::kLoraDio1, GPIO_MODE_INPUT);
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
    // and an update's piece and ack) besides the log calls.
    if (xTaskCreate(task, "lora", 6144, nullptr, c5lt::kTaskPriority, &waiter) != pdPASS) {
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
    if (xTaskCreate(workerTask, "update", kWorkerStack, nullptr, c5lt::kTaskPriority - 1, nullptr) != pdPASS)
        ESP_LOGE(kTag, "update: no memory for the worker task");
    ESP_LOGW(kTag, "update mode: waiting for the base station");
    return true;
}

void snapshot(hw::Lora& out) {
    out = hw::Lora();
    out.txEnabled = C5LT_LORA_TX;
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
    out.kept = keeper->kept(), out.lent = keeper->lent(), out.made = keeper->made();
    snprintf(out.owner, sizeof out.owner, "%s", keeper->owner());
    snprintf(out.borrower, sizeof out.borrower, "%s", keeper->borrower());
    out.openLeftMs = keeper->openLeftMs(nowMs());
    out.rowLeftMs = keeper->rowLeftMs(nowMs());
    out.khz = radio.khz();
    xSemaphoreGive(lock);
    return true;
}

const char* pairFromPage(Pair what) {
    if (!lock || !keeper) return "LoRa not running";
    if ((what == Pair::Remove || what == Pair::Open) && race::active()) return "a round is on";
    const char* why = nullptr;
    xSemaphoreTake(lock, portMAX_DELAY);
    switch (what) {
    case Pair::Open: keeper->openUp(nowMs()); break;
    case Pair::Close: keeper->shut(); break;
    case Pair::Keep:
        if (keeper->is() != pairing::Keeper::Is::Owned) why = "it has no owner";
        else if (!keeper->keep()) why = "the storage does not take it";
        break;
    case Pair::Remove:
        if (keeper->is() == pairing::Keeper::Is::Unowned) why = "it has no owner";
        else if (!keeper->mayRemove()) why = "its owner is kept: only their base station can remove them";
        else if (!keeper->remove()) why = "the storage does not take it";
        break;
    }
    xSemaphoreGive(lock);
    return why;
}

TxTest txTest() {
    TxTest r;
#if !C5LT_LORA_TX
    r.error = "this build does not transmit";
    return r;
#else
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
#endif
}

void pass(uint8_t slot0Based, uint64_t peakMonoUs, uint16_t peak) {
    if (!station) return;
    portENTER_CRITICAL(&stationLock);
    station->addPass(slot0Based, (uint32_t)(peakMonoUs / 1000), peak);
    portEXIT_CRITICAL(&stationLock);
}

}  // namespace lora
