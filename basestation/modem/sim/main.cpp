// The simulator receiver, on the base station's receiver board (BETAFPV 2.4
// GHz Nano: ESP8285 + SX1280 with a PA/LNA) in place of the modem (src/):
// follows the pilot's ExpressLRS handset, only listening, and sends each
// stick packet that passes to the base station at once (common/sim_frame.h).
// The base station is the computer's game controller meanwhile.
//
// It cannot transmit: the radio's driver (sx1280_rx.h) has no command for
// it, and the amplifier's transmit pin is low from the first line of setup.
//
// The way into the bootloader works from its first second, whatever the
// radio does: the UART comes first, the radio stays in reset until the base
// station says whom to follow, and no wait is longer than its start takes
// (25 ms), while the UART's interrupt keeps what comes in. Without that the
// board could only be flashed again by a button inside its case.
//
// The UID is in RAM only, until the board restarts or the base station is
// back at its normal work, which its settings for the modem show.
#include <Arduino.h>

#include "board.h"
#include "elrs_follow.h"
#include "sim_frame.h"
#include "sx1280_rx.h"

namespace {

constexpr char kVersion[] = "c5-sim-receiver 1";
constexpr uint32_t kRadioAgainMs = 1000;    // a radio that did not answer is started again
constexpr uint32_t kDeafMs = 60000;         // and one that has heard nothing at all for so long, as the modem's
constexpr uint32_t kStatusLateMs = 50;      // with no stick packet to go after, the status goes this late
constexpr unsigned kFifo = 128;             // the UART's, in bytes

Sx1280Rx radio;
elrs::Follower follower;
modem::Parser parser;
modem::LoaderCommand loader;
sim::Follow order;            // id 0: none, the radio is off
uint32_t radioAtMs = 0;       // the radio's last start
uint32_t heardAtMs = 0;       // the last packet of any kind, or that start
uint32_t statusAtMs = 0;

volatile bool packetEnded = false;
volatile uint32_t packetEndUs = 0;
IRAM_ATTR void onDio1() {
    packetEndUs = micros();
    packetEnded = true;
}

void send(uint8_t type, const uint8_t* data, size_t n) {
    uint8_t frame[4 + 64];
    size_t len = modem::encode(type, data, n, frame, sizeof frame);
    if (len) Serial.write(frame, len);
}

void info() { send(modem::kInfo, (const uint8_t*)kVersion, sizeof kVersion - 1); }

void sendSticks(const uint8_t* packet, uint32_t endUs) {
    sim::Sticks s;
    memcpy(s.content, packet + 1, sizeof s.content);
    s.counter = follower.counter();
    s.switches = follower.switches();
    // What is still in the UART's way counts as held.
    uint32_t ahead = kFifo - (uint32_t)Serial.availableForWrite();
    s.heldUs = micros() - endUs + sim::wireUs(ahead);
    uint8_t data[sim::kSticksBytes];
    send(sim::kSticks, data, sim::encodeSticks(s, data));
}

void sendStatus(uint32_t now) {
    statusAtMs = now;
    sim::Status s;
    s.id = order.id;
    s.radio = !order.id ? sim::Radio::Off : radio.dead() ? sim::Radio::Dead : sim::Radio::On;
    s.state = follower.state();
    s.otherRate = follower.otherRate();
    s.switches = follower.switches();
    s.silentEvery = follower.silentEvery();
    s.ppm = (int16_t)follower.ppm();
    s.counts = follower.counts();
    uint8_t data[sim::kStatusBytes];
    send(sim::kStatus, data, sim::encodeStatus(s, data));
    digitalWrite(board::kLed, order.id && s.state == elrs::State::Following ? HIGH : LOW);
}

// The packet that DIO1 told of: read, checked and sent on, and only then the
// radio listens again, on the channel of the next slot.
void takePacket() {
    if (!packetEnded) return;
    packetEnded = false;
    if (radio.dead()) return;
    uint32_t endUs = packetEndUs;
    uint8_t packet[elrs::kPacket];
    radio.read(packet);
    bool sticks = follower.packet(packet, endUs) == elrs::Follower::Heard::Sticks;
    if (sticks) sendSticks(packet, endUs);
    radio.listen(follower.channel());
    uint32_t now = millis();
    heardAtMs = now;
    if (sticks && now - statusAtMs >= sim::kStatusEveryMs) sendStatus(now);
}

void startRadio() {
    detachInterrupt(digitalPinToInterrupt(board::kDio1));   // no edges of the reset
    bool runs = radio.begin(elrs::keysOf(order.uid).invertIq);
    packetEnded = false;
    if (runs) {
        attachInterrupt(digitalPinToInterrupt(board::kDio1), onDio1, RISING);
        radio.listen(follower.channel());
    }
    radioAtMs = heardAtMs = millis();
}

void follow(const sim::Follow& f) {
    if (f.rate != elrs::kLora500.number) return;   // its status will not name this order
    bool same = order.id && !memcmp(order.uid, f.uid, sizeof f.uid);
    order = f;
    if (same) {
        follower.resetCounts();
        return;
    }
    follower.start(elrs::kLora500, order.uid, micros());
    startRadio();
}

void stop() {
    detachInterrupt(digitalPinToInterrupt(board::kDio1));
    radio.off();
    order = sim::Follow();
    follower = elrs::Follower();
}

void rebootToLoader() {
    Serial.flush();
    ESP.rebootIntoUartDownloadMode();
}

void fromBase() {
    while (Serial.available()) {
        uint8_t b = (uint8_t)Serial.read();
        if (loader.feed(b)) rebootToLoader();
        if (!parser.feed(b, millis())) continue;
        switch (parser.type()) {
        case modem::kHello:
            info();
            break;
        case modem::kBootloader:
            rebootToLoader();
            break;
        case modem::kConfig:   // it wants its modem: nobody flies
            stop();
            break;
        case sim::kFollow: {
            sim::Follow f;
            if (sim::decodeFollow(parser.data(), parser.size(), &f)) follow(f);
            break;
        }
        default:
            break;
        }
    }
}

void careForRadio(uint32_t now) {
    if (now - radioAtMs < kRadioAgainMs) return;
    if (radio.dead() || now - heardAtMs >= kDeafMs) {
        startRadio();
    } else if (digitalRead(board::kDio1) && !packetEnded) {   // its edge was missed: the next one would be too
        radio.listen(follower.channel());
    }
}

}  // namespace

void setup() {
    digitalWrite(board::kTxEn, LOW);   // before it is an output: it never is high
    pinMode(board::kTxEn, OUTPUT);
    Serial.setRxBufferSize(1024);
    Serial.begin(modem::kBaud);
    info();
    pinMode(board::kRxEn, OUTPUT);
    digitalWrite(board::kRxEn, HIGH);
    pinMode(board::kLed, OUTPUT);
    digitalWrite(board::kLed, LOW);
    radio.pins();
}

void loop() {
    takePacket();
    if (order.id && !radio.dead()) {
        follower.tick(micros());
        if (follower.channel() != radio.channel()) {
            radio.standby();
            // One that ended just before: takePacket() listens again.
            if (packetEnded) takePacket();
            else radio.listen(follower.channel());
        }
    }
    fromBase();
    takePacket();
    uint32_t now = millis();
    if (order.id) careForRadio(now);
    if (now - statusAtMs >= sim::kStatusEveryMs + kStatusLateMs) sendStatus(now);
}
