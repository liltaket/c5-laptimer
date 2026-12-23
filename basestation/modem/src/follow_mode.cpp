#include "follow_mode.h"

#include <Arduino.h>
#include <string.h>
#include <user_interface.h>

#include "board.h"
#include "elrs_follow.h"
#include "sim_frame.h"
#include "sx1280_rx.h"

namespace follow_mode {
namespace {

constexpr uint32_t kRadioAgainMs = 1000;    // a radio that did not answer is started again
constexpr uint32_t kDeafMs = 60000;         // and one that has heard nothing at all for so long, as the modem's
constexpr uint32_t kStatusLateMs = 50;      // with no stick packet to go after, the status goes this late
constexpr uint32_t kOwnUs = 2000;           // the longest that loop() keeps from the core
constexpr uint32_t kLateUs = 60;            // from when a packet should end until it has been taken, at most
constexpr unsigned kFifo = 128;             // the UART's, in bytes
constexpr size_t kLongestAnswer = 4 + sim::kSpeedBytes + 4 + sim::kStatusBytes;   // to one frame

bool active = false;
Sx1280Rx radio;
elrs::Follower follower;
modem::Parser parser;
modem::LoaderCommand loader;
sim::Follow order;
uint32_t baud = modem::kBaud;
uint32_t frameAtMs = 0;       // the last good frame, which keeps a faster speed
uint32_t radioAtMs = 0;       // the radio's last start
uint32_t heardAtMs = 0;       // the last packet of any kind, or that start
uint32_t passedEndUs = 0;     // the end of the last packet that was the handset's
uint32_t statusAtMs = 0;
char* uartBuffer = nullptr;   // the start of what the core receives into

volatile bool packetEnded = false;
volatile uint32_t packetEndUs = 0;
IRAM_ATTR void onDio1() {
    packetEndUs = micros();
    packetEnded = true;
}

uint32_t bytesAhead() { return kFifo - (uint32_t)Serial.availableForWrite(); }

void info() {
    char text[80];
    int n = snprintf(text, sizeof text, "%s follows a handset, %s", board::kVersion, modem::kRadioOff);
    board::send(modem::kInfo, (const uint8_t*)text, (size_t)n);
}

// Sends a frame's start before its data and check are ready, as those take
// some microseconds and are, long before the UART gets to them.
void sendSticks(const uint8_t* packet, uint32_t endUs) {
    const uint8_t head[3] = {modem::kSync, sim::kSticks, sim::kSticksBytes};
    sim::Sticks s;
    // What is still in the UART's way counts as held. (Mostly nothing is,
    // and the division is slow.)
    uint32_t ahead = bytesAhead(), waitUs = ahead ? sim::wireUs(ahead, baud) : 0;
    s.heldUs = micros() - endUs + waitUs;
    Serial.write(head, sizeof head);
    memcpy(s.content, packet + 1, sizeof s.content);
    s.counter = follower.counter();
    s.switches = follower.switches();
    uint8_t rest[sim::kSticksBytes + 1];
    size_t n = sim::encodeSticks(s, rest);
    rest[n] = modem::crc8(rest, n, modem::crc8(head + 1, 2));
    Serial.write(rest, n + 1);
}

void sendStatus() {
    statusAtMs = millis();
    sim::Status s;
    s.id = order.id;
    s.radio = radio.dead() ? sim::Radio::Dead : sim::Radio::On;
    s.state = follower.state();
    s.otherRate = follower.otherRate();
    s.switches = follower.switches();
    s.silentEvery = follower.silentEvery();
    s.ppm = (int16_t)follower.ppm();
    s.counts = follower.counts();
    uint8_t data[sim::kStatusBytes];
    board::send(sim::kStatus, data, sim::encodeStatus(s, data));
    digitalWrite(board::kLed, s.state == elrs::State::Following ? HIGH : LOW);
}

// The packet that DIO1 told of: read, checked and sent on, and only then the
// radio listens again, on the channel of the next slot. True if there was one.
bool takePacket() {
    if (!packetEnded) return false;
    packetEnded = false;
    if (radio.dead()) return false;
    uint32_t endUs = packetEndUs;
    uint8_t packet[elrs::kPacket];
    radio.read(packet);
    elrs::Follower::Heard heard = follower.packet(packet, endUs);
    bool sticks = heard == elrs::Follower::Heard::Sticks;
    if (sticks) sendSticks(packet, endUs);
    radio.listen(follower.channel());
    if (heard != elrs::Follower::Heard::No) passedEndUs = endUs;
    heardAtMs = millis();
    if (sticks && heardAtMs - statusAtMs >= sim::kStatusEveryMs) sendStatus();
    return true;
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

bool readOrder(const uint8_t* data, size_t n, sim::Follow* f) {
    return sim::decodeFollow(data, n, f) && f->rate == elrs::kLora500.number;
}

void follow(const sim::Follow& f) {
    bool same = order.id && !memcmp(order.uid, f.uid, sizeof f.uid);
    order = f;
    if (same) {
        follower.resetCounts();
    } else {
        follower.start(elrs::kLora500, order.uid, micros());
        startRadio();
    }
    sendStatus();
}

// The base station has changed already, perhaps in the middle of a frame. The
// line then rests for a byte, or it would not find where the next one starts.
void setSpeed(uint32_t to) {
    if (to == baud) return;
    Serial.flush();
    Serial.updateBaudRate(to);
    baud = to;
    delayMicroseconds(sim::wireUs(1, modem::kBaud) + 1);
}

// Whether an answer sent now would still be in the UART when the next packet
// ends, and hold its sticks up. Then the base station's frame waits for that
// packet, a millisecond or so; also a change of the speed, which waits until
// the UART is empty. A packet that should have ended just now is near too: it
// may be a little late, or not taken yet.
bool packetIsNear() {
    if (follower.state() != elrs::State::Following) return false;
    uint32_t slot = elrs::kLora500.slotUs, leftUs = slot - (micros() - passedEndUs) % slot;
    return leftUs > slot - kLateUs || leftUs < sim::wireUs(bytesAhead() + kLongestAnswer, baud);
}

// What was read stays in the core's buffer until it is written over.
void wipeUartBuffer() {
    size_t size = Serial.getRxBufferSize();
    noInterrupts();
    size_t unread = Serial.peekAvailable();     // all that came is in the buffer now
    if (unread) unread = (size_t)Serial.available();   // and may go on at its start
    size_t at = (size_t)(Serial.peekBuffer() - uartBuffer) + unread;
    for (size_t n = unread; n < size; ++n, ++at) uartBuffer[at < size ? at : at - size] = 0;
    interrupts();
}

void leaveRadio() {
    detachInterrupt(digitalPinToInterrupt(board::kDio1));
    radio.release();
    digitalWrite(board::kRxEn, LOW);
    digitalWrite(board::kLed, LOW);
}

void end() {
    setSpeed(modem::kBaud);
    Serial.flush();
    leaveRadio();
    order = sim::Follow();
    follower = elrs::Follower();
    parser = modem::Parser();
    loader = modem::LoaderCommand();
    wipeUartBuffer();
    active = false;
    system_update_cpu_freq(SYS_CPU_80MHZ);
}

// The ROM loader finds esptool's speed by itself and has the UART's and the
// CPU's clocks as the core left them. All is put back as in the modem's mode,
// from which it is known to work: the CPU's speed, on which the ROM's delays
// depend, and the radio's reset pin, which is also one of the pins that
// choose how the ESP8285 starts and has to be high then.
void rebootToLoader() {
    setSpeed(modem::kBaud);
    Serial.flush();
    leaveRadio();
    system_update_cpu_freq(SYS_CPU_80MHZ);
    ESP.rebootIntoUartDownloadMode();
}

// One frame at most, so that packetIsNear() is asked before each. True for a
// kConfig, which is still in the parser.
bool fromBase() {
    if (!Serial.available() || packetIsNear()) return false;
    while (Serial.available()) {
        uint8_t b = (uint8_t)Serial.read();
        if (loader.feed(b)) rebootToLoader();
        if (!parser.feed(b, millis())) continue;
        frameAtMs = millis();
        switch (parser.type()) {
        case modem::kHello:
            info();
            break;
        case modem::kBootloader:
            rebootToLoader();
            break;
        case modem::kConfig:
            return true;
        case sim::kFollow: {
            sim::Follow f;
            if (readOrder(parser.data(), parser.size(), &f)) follow(f);
            break;
        }
        case sim::kSpeed: {
            uint32_t to;
            if (!sim::decodeSpeed(parser.data(), parser.size(), &to)) break;
            setSpeed(to);
            uint8_t data[sim::kSpeedBytes];
            board::send(sim::kSpeedIs, data, sim::encodeSpeed(baud, data));
            sendStatus();
            break;
        }
        default:   // kTx too: nothing is sent on the air
            break;
        }
        return false;
    }
    return false;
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

void setup() { uartBuffer = const_cast<char*>(Serial.peekBuffer()); }   // nothing was read: its start

bool on() { return active; }

bool start(const uint8_t* data, size_t n) {
    sim::Follow f;
    if (!readOrder(data, n, &f)) return false;
    detachInterrupt(digitalPinToInterrupt(board::kDio1));   // the modem's
    digitalWrite(board::kTxEn, LOW);   // before it is an output: it never is high
    pinMode(board::kTxEn, OUTPUT);
    digitalWrite(board::kRxEn, HIGH);
    pinMode(board::kRxEn, OUTPUT);
    active = true;
    system_update_cpu_freq(SYS_CPU_160MHZ);
    frameAtMs = millis();
    radio.pins();
    follow(f);
    return true;
}

// It goes round here, and the core gets its time right after a packet, when
// the next one is farthest away.
bool loop(Config* config) {
    uint32_t from = micros();
    bool gone = false;
    do {
        gone |= takePacket();
        if (!radio.dead()) {
            follower.tick(micros());
            if (follower.channel() != radio.channel()) {
                radio.standby();
                // One that ended just before: takePacket() listens again.
                if (packetEnded) gone |= takePacket();
                else radio.listen(follower.channel());
            }
        }
        if (fromBase()) {
            config->size = parser.size();
            memcpy(config->data, parser.data(), sizeof config->data);
            end();
            return true;
        }
        gone |= takePacket();
        uint32_t now = millis();
        careForRadio(now);
        if (now - statusAtMs >= sim::kStatusEveryMs + kStatusLateMs) sendStatus();
        if (baud != modem::kBaud && now - frameAtMs >= sim::kSpeedKeptMs && !packetIsNear()) setSpeed(modem::kBaud);
    } while (!gone && micros() - from < kOwnUs);
    return false;
}

}  // namespace follow_mode

// The core calls this before every loop(), and its own sets the CPU to the
// speed of the build, the modem's, each time. Nothing else depends on it: the
// UART, SPI and micros() run on the bus's 80 MHz, and system_update_cpu_freq()
// tells delayMicroseconds().
extern "C" void preloop_update_frequency() {
    system_update_cpu_freq(follow_mode::on() ? SYS_CPU_160MHZ : SYS_CPU_80MHZ);
}
