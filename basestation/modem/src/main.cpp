// LoRa modem for the base station, on a BETAFPV 2.4 GHz Nano receiver
// (ESP8285 + SX1280 with a PA/LNA). It only moves packets: frames from the
// base station's UART (common/modem_frame.h) go out on the air, packets
// heard go back up. The radio settings are the timer's (firmware/src/
// lora_air.h): CR 4/5, explicit header, CRC on, the default sync word. The
// frequency, the power and the spreading factor and bandwidth come from the
// base station (modem_frame.h: kConfig); the radio stays off until then.
// While it listens it reads the noise and reports it (kNoise), so the base
// station can show what the computer next to it adds.
//
// It also obeys ExpressLRS's bootloader command (the CRSF frame
// EC 04 32 62 6C 0A), so the board can be flashed through the base station
// exactly as it could with ExpressLRS on it.
#include <Arduino.h>
#include <RadioLib.h>

#include "modem_frame.h"

namespace {

// The receiver's pins (its ExpressLRS hardware layout).
constexpr int kNss = 15, kDio1 = 4, kReset = 2, kBusy = 5;
constexpr int kRxEn = 9, kTxEn = 10;
constexpr int kLed = 16;
constexpr char kVersion[] = "c5-gate-modem 4";

SX1280 radio = new Module(kNss, kDio1, kReset, kBusy);
modem::Parser parser;
volatile bool dio1Flag = false;
int radioState = RADIOLIB_ERR_UNKNOWN;
modem::Radio config;
bool configured = false;
uint32_t ledOffAt = 0;

// One window of noise readings. A packet sent or heard in it, or heard in
// the window after (it may have started in this one), and the window is not
// sent.
struct Noise {
    float sum = 0, peak = -128;
    int count = 0;
    uint32_t startMs = 0, nextMs = 0;
    bool spoiled = false;   // a packet sent or heard in this window
    bool heard = false;     // a packet heard in this window
    bool held = false;      // the last clean window, waiting for this one
    int8_t heldMean = 0, heldPeak = 0;
} noise;

IRAM_ATTR void onDio1() { dio1Flag = true; }

void send(uint8_t type, const uint8_t* data, size_t n) {
    uint8_t frame[modem::kMaxFrame];
    size_t len = modem::encode(type, data, n, frame, sizeof frame);
    if (len) Serial.write(frame, len);
}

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

// ExpressLRS's "reboot into the bootloader" CRSF frame, in the raw bytes.
bool bootloaderRequested(uint8_t b) {
    static const uint8_t kBl[] = {0xEC, 0x04, 0x32, 0x62, 0x6C, 0x0A};
    static size_t matched = 0;
    matched = b == kBl[matched] ? matched + 1 : (b == kBl[0] ? 1 : 0);
    if (matched < sizeof kBl) return false;
    matched = 0;
    return true;
}

int8_t toInt8(float dbm) { return (int8_t)(dbm < -128 ? -128 : dbm > 0 ? 0 : dbm - 0.5f); }

// One reading every kNoiseEveryMs while the radio listens.
void readNoise() {
    uint32_t now = millis();
    if (!configured || radioState != RADIOLIB_ERR_NONE || (int32_t)(now - noise.nextMs) < 0) return;
    noise.nextMs = now + modem::kNoiseEveryMs;
    if (!noise.count) noise.startMs = now;
    float v = radio.getRSSI(false);
    noise.sum += v;
    if (v > noise.peak) noise.peak = v;
    ++noise.count;
    if (now - noise.startMs < modem::kNoiseWindowMs) return;
    if (noise.held && !noise.heard) {
        uint8_t out[2] = {(uint8_t)noise.heldMean, (uint8_t)noise.heldPeak};
        send(modem::kNoise, out, sizeof out);
    }
    noise.held = !noise.spoiled;
    noise.heldMean = toInt8(noise.sum / noise.count);
    noise.heldPeak = toInt8(noise.peak);
    noise.sum = 0;
    noise.peak = -128;
    noise.count = 0;
    noise.spoiled = noise.heard = false;
}

void rebootToLoader() {
    Serial.flush();
    ESP.rebootIntoUartDownloadMode();
}

}  // namespace

void setup() {
    pinMode(kLed, OUTPUT);
    digitalWrite(kLed, LOW);
    Serial.setRxBufferSize(512);
    Serial.begin(modem::kBaud);
    startRadio();
    info();
}

void loop() {
    while (Serial.available()) {
        uint8_t b = (uint8_t)Serial.read();
        if (bootloaderRequested(b)) rebootToLoader();
        if (!parser.feed(b, millis())) continue;
        switch (parser.type()) {
        case modem::kTx:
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
        default:
            break;
        }
    }
    if (dio1Flag) {
        dio1Flag = false;
        received();
    }
    readNoise();
    if (ledOffAt && (int32_t)(millis() - ledOffAt) >= 0) {
        digitalWrite(kLed, LOW);
        ledOffAt = 0;
    }
    if (configured && radioState != RADIOLIB_ERR_NONE) {
        static uint32_t retryAt = 0;
        if ((int32_t)(millis() - retryAt) >= 0) {
            retryAt = millis() + 5000;
            startRadio();
            info();
        }
    }
}
