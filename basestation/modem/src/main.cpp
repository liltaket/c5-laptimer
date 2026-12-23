// LoRa modem for the base station, on a BETAFPV 2.4 GHz Nano receiver
// (ESP8285 + SX1280 with a PA/LNA). It only moves packets: frames from the
// base station's UART (common/modem_frame.h) go out on the air, packets
// heard go back up. The radio settings are the timer's (firmware/src/
// lora_air.h): CR 4/5, explicit header, CRC on, the default sync word. The
// frequency, the power and the spreading factor and bandwidth come from the
// base station (modem_frame.h: kConfig); the radio stays off until then.
// It reads the noise and reports it (kNoise), so the base station can show
// what the computer next to it adds: right after each packet heard, as the
// base station polls again only after a pause, or while nothing is sent.
// A packet heard is handled before any frame from the base station.
//
// It also obeys ExpressLRS's bootloader command (the CRSF frame
// EC 04 32 62 6C 0A), so the board can be flashed through the base station
// exactly as it could with ExpressLRS on it.
//
// For a pilot in a simulator the board does something else: from a
// sim::kFollow until the next kConfig none of this runs (follow_mode.h).
#include <Arduino.h>
#include <RadioLib.h>

#include "board.h"
#include "follow_mode.h"
#include "modem_frame.h"
#include "sim_frame.h"

void board::send(uint8_t type, const uint8_t* data, size_t n) {
    uint8_t frame[modem::kMaxFrame];
    size_t len = modem::encode(type, data, n, frame, sizeof frame);
    if (len) Serial.write(frame, len);
}

namespace {

using namespace board;

SX1280 radio = new Module(kNss, kDio1, kReset, kBusy);
modem::Parser parser;
modem::LoaderCommand loader;
volatile bool dio1Flag = false;
int radioState = RADIOLIB_ERR_UNKNOWN;
modem::Radio config;
bool configured = false;
uint32_t ledOffAt = 0;
uint32_t retryAt = 0;   // when a radio that did not start is tried again

struct Readings {
    float sum = 0, peak = -128;
    int count = 0;
    void add(float v) {
        sum += v;
        if (v > peak) peak = v;
        ++count;
    }
};

// One window of noise readings. The quiet ones, taken right after a packet
// heard, always count. The periodic ones count only in a window with no
// packet sent or heard in it, nor heard in the window after (it may have
// started in this one).
struct Noise {
    Readings quiet, periodic;
    uint32_t startMs = 0, nextMs = 0;
    bool spoiled = false;   // a packet sent or heard in this window
    bool heard = false;     // a packet heard in this window
    bool held = false;      // the last clean window, waiting for this one
    int8_t heldMean = 0, heldPeak = 0;
} noise;

IRAM_ATTR void onDio1() { dio1Flag = true; }

void info() {
    char text[modem::kMaxData];
    int n = configured ? snprintf(text, sizeof text, "%s radio %d, %lu kHz, SF%u %lu kHz wide, %d dBm", kVersion,
                                  radioState, (unsigned long)config.khz, config.mod.sf,
                                  (unsigned long)(config.mod.bwHz / 1000), config.dbm)
                       : snprintf(text, sizeof text, "%s %s", kVersion, modem::kRadioOff);
    send(modem::kInfo, (const uint8_t*)text, n > 0 ? (size_t)n : 0);
}

void blink() {
    digitalWrite(kLed, HIGH);
    ledOffAt = millis() + 30;
}

void startRadio() {
    radioState = radio.begin(config.khz / 1000.0f, config.mod.bwHz / 1000.0f, config.mod.sf, 5,
                             RADIOLIB_SX128X_SYNC_WORD_PRIVATE, config.dbm, air::kPreambleSymbols);
    if (radioState == RADIOLIB_ERR_NONE) {
        radio.setRfSwitchPins(kRxEn, kTxEn);
        radio.setDio1Action(onDio1);
        radioState = radio.startReceive();
    }
}

void transmit(const uint8_t* data, size_t n) {
    uint8_t ok = 0;
    if (radioState == RADIOLIB_ERR_NONE && n && n <= RADIOLIB_SX128X_MAX_PACKET_LENGTH) {
        ok = radio.transmit(data, n) == RADIOLIB_ERR_NONE;
        blink();
    }
    dio1Flag = false;   // TxDone, not a packet
    noise.spoiled = true;
    radio.startReceive();
    send(modem::kTxDone, &ok, 1);
}

void received() {
    noise.spoiled = noise.heard = true;
    uint8_t buf[2 + modem::kMaxData];
    size_t n = radio.getPacketLength();
    if (n && n <= modem::kMaxData - 2 && radio.readData(buf + 2, n) == RADIOLIB_ERR_NONE) {
        float rssi = radio.getRSSI(), snr = radio.getSNR();
        buf[0] = (uint8_t)(int8_t)(rssi < -128 ? -128 : rssi);
        buf[1] = (uint8_t)(int8_t)(snr * 4);
        send(modem::kRx, buf, n + 2);
        blink();
    }
    radio.startReceive();
    // The timer is done and the base station waits before its next poll.
    for (int i = 0; i < modem::kQuietReadings; ++i) {
        delayMicroseconds(500);
        noise.quiet.add(radio.getRSSI(false));
    }
}

// The base station's radio settings: the radio (re)started with them, and
// the settings it runs answered, or nothing if they were refused.
void configure(const uint8_t* data, size_t n) {
    modem::Radio r;
    if (!modem::decodeRadio(data, n, &r)) {
        send(modem::kConfigured, nullptr, 0);
        return;
    }
    config = r;
    configured = true;
    noise = Noise();
    dio1Flag = false;
    startRadio();
    uint8_t out[modem::kRadioBytes];
    if (radioState == RADIOLIB_ERR_NONE) send(modem::kConfigured, out, modem::encodeRadio(config, out));
    else send(modem::kConfigured, nullptr, 0);
    info();
}

int8_t toInt8(float dbm) { return (int8_t)(dbm < -128 ? -128 : dbm > 0 ? 0 : dbm - 0.5f); }

void sendNoise(const Readings& r) {
    uint8_t out[2] = {(uint8_t)toInt8(r.sum / r.count), (uint8_t)toInt8(r.peak)};
    send(modem::kNoise, out, sizeof out);
}

// One periodic reading every kNoiseEveryMs while the radio listens, and a
// report every kNoiseWindowMs: of the quiet readings if there are any, else
// of the periodic ones of the window before if both windows were clean.
void readNoise() {
    uint32_t now = millis();
    if (!configured || radioState != RADIOLIB_ERR_NONE || (int32_t)(now - noise.nextMs) < 0) return;
    noise.nextMs = now + modem::kNoiseEveryMs;
    if (!noise.periodic.count) noise.startMs = now;
    noise.periodic.add(radio.getRSSI(false));
    if (now - noise.startMs < modem::kNoiseWindowMs) return;
    if (noise.quiet.count) {
        sendNoise(noise.quiet);
        noise.held = false;
    } else {
        if (noise.held && !noise.heard) {
            uint8_t out[2] = {(uint8_t)noise.heldMean, (uint8_t)noise.heldPeak};
            send(modem::kNoise, out, sizeof out);
        }
        noise.held = !noise.spoiled;
        noise.heldMean = toInt8(noise.periodic.sum / noise.periodic.count);
        noise.heldPeak = toInt8(noise.periodic.peak);
    }
    noise.quiet = noise.periodic = Readings();
    noise.spoiled = noise.heard = false;
}

// The radio is the other mode's: here all is as before the first kConfig.
void handOver() {
    configured = dio1Flag = false;
    radioState = RADIOLIB_ERR_UNKNOWN;
    ledOffAt = 0;
    parser = modem::Parser();   // it holds the UID
}

void rebootToLoader() {
    Serial.flush();
    ESP.rebootIntoUartDownloadMode();
}

}  // namespace

void setup() {
    pinMode(kLed, OUTPUT);
    digitalWrite(kLed, LOW);
    Serial.setRxBufferSize(1024);   // a few of the longest frames
    Serial.begin(modem::kBaud);
    follow_mode::setup();
    info();
}

// A packet heard, before it is overwritten by the next one sent.
void takePacket() {
    if (!dio1Flag) return;
    dio1Flag = false;
    received();
}

void loop() {
    if (follow_mode::on()) {
        follow_mode::Config c;
        if (!follow_mode::loop(&c)) return;
        retryAt = millis();
        configure(c.data, c.size);
    }
    takePacket();
    while (Serial.available()) {
        uint8_t b = (uint8_t)Serial.read();
        if (loader.feed(b)) rebootToLoader();
        if (!parser.feed(b, millis())) continue;
        switch (parser.type()) {
        case modem::kTx:
            takePacket();
            transmit(parser.data(), parser.size());
            break;
        case modem::kHello:
            info();
            break;
        case modem::kConfig:
            configure(parser.data(), parser.size());
            break;
        case modem::kBootloader:
            rebootToLoader();
            break;
        case sim::kFollow:
            if (!follow_mode::start(parser.data(), parser.size())) break;
            handOver();
            return;
        default:
            break;
        }
    }
    takePacket();
    readNoise();
    if (ledOffAt && (int32_t)(millis() - ledOffAt) >= 0) {
        digitalWrite(kLed, LOW);
        ledOffAt = 0;
    }
    if (configured && radioState != RADIOLIB_ERR_NONE) {
        if ((int32_t)(millis() - retryAt) >= 0) {
            retryAt = millis() + 5000;
            startRadio();
            info();
        }
    }
}
