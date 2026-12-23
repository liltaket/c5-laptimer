// Frames on the UART between the base station (ESP32-S3) and its LoRa modem
// (the ESP8285 + SX1280 receiver board, modem/):
//
//   kSync, type, length, data (length bytes), CRC-8 (poly 0xD5) of type,
//   length and data
//
// Base -> modem: kTx (a LoRa packet to send), kHello (the modem answers with
// kInfo), kConfig (Radio: the modem starts its radio with it and answers
// kConfigured), kBootloader (reboot into the ESP8285 ROM loader, to flash it).
// Modem -> base: kRx (RSSI dBm int8, SNR in quarter dB int8, the packet),
// kTxDone (1 sent, 0 failed), kInfo (a short text: version and radio state),
// kConfigured (the Radio it now runs, or nothing if it refused the config),
// kNoise (the receiver's noise over kNoiseWindowMs: mean and highest
// reading, int8 dBm each). The modem reads it right after each packet it
// hears, when neither end sends, and otherwise every kNoiseEveryMs; a
// window of those with a packet in it is not sent.
// A modem sends kInfo when it starts, and again after kConfig. Its radio
// stays off until kConfig, and its kInfo text then ends in kRadioOff.
//
// The modem's boot messages and any noise between frames are skipped: a frame
// comes in one burst, so a pause of kGapMs inside one starts the search for
// the next sync byte again (noise may hold one). No Arduino here:
// test/test_modem_frame.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../../firmware/src/lora_air.h"
#include "../../firmware/src/sx1281.h"

namespace modem {

constexpr uint8_t kSync = 0xA5;
// The longest packet (sx1281.h kMaxPayload, a firmware update's piece) with
// kRx's two bytes in front.
constexpr size_t kMaxData = 255;
constexpr size_t kMaxFrame = 4 + kMaxData;
constexpr uint32_t kGapMs = 20;   // the longest frame takes 6.2 ms; an interrupt on either end may stretch it
constexpr uint32_t kBaud = 420000;   // what the receiver's ExpressLRS used; its bootloader command works at it

enum Type : uint8_t {
    kTx = 0x01,
    kHello = 0x02,
    kConfig = 0x03,
    kBootloader = 0x7F,
    kRx = 0x81,
    kTxDone = 0x82,
    kInfo = 0x83,
    kConfigured = 0x84,
    kNoise = 0x85,
};
constexpr uint32_t kNoiseWindowMs = 500, kNoiseEveryMs = 25;
constexpr int kQuietReadings = 4;   // after each packet heard, 0.5 ms apart

// The modem's radio, all from the base station: the frequency, the SX1280's
// own output power and the LoRa modulation (firmware/src/lora_air.h). The
// power is in the steps the receiver's ExpressLRS used, -10 to +1 dBm into
// its amplifier for 10 to 100 mW out: about kAmpGainDb of gain.
constexpr int kMinTxDbm = -10, kMaxTxDbm = 1;
constexpr int kAmpGainDb = 20;
constexpr char kRadioOff[] = "radio off";
constexpr uint32_t kBandLowKhz = 2400000, kBandHighKhz = 2483500;   // the whole channel stays inside
static_assert(kMaxData == 2 + sx::kMaxPayload && kMaxData <= 255, "kRx carries the longest packet; one length byte");

struct Radio {
    uint32_t khz = 0;
    int8_t dbm = 0;
    air::Modulation mod = air::kModulation;
};
constexpr size_t kRadioBytes = 10;
size_t encodeRadio(const Radio& r, uint8_t* out);   // kRadioBytes
// False if n is wrong or a value is outside the limits above.
bool decodeRadio(const uint8_t* data, size_t n, Radio* out);

uint8_t crc8(const uint8_t* data, size_t n, uint8_t crc = 0);
// The whole frame into out; 0 if n is over kMaxData or cap is too small.
size_t encode(uint8_t type, const uint8_t* data, size_t n, uint8_t* out, size_t cap);

// ExpressLRS's "reboot into the bootloader" CRSF frame (EC 04 32 62 6C 0A) in
// the raw bytes, whatever they are part of: the other way than kBootloader
// into the ESP8285's ROM loader, which host/flash_modem.py uses.
class LoaderCommand {
public:
    // True when b was its last byte.
    bool feed(uint8_t b);

private:
    uint8_t matched_ = 0;
};

class Parser {
public:
    // True when b completed a good frame: then type() and data() hold it
    // until the next feed(). nowMs: when b arrived.
    bool feed(uint8_t b, uint32_t nowMs);
    uint8_t type() const { return type_; }
    const uint8_t* data() const { return data_; }
    size_t size() const { return len_; }
    uint32_t badFrames() const { return bad_; }
    // The line has changed its speed: what has come of a frame is not one.
    void drop() { state_ = kWaitSync; }

private:
    enum State : uint8_t { kWaitSync, kType, kLength, kData, kCrc };
    State state_ = kWaitSync;
    uint8_t type_ = 0, len_ = 0, got_ = 0;
    uint32_t lastMs_ = 0;
    uint8_t data_[kMaxData] = {};
    uint32_t bad_ = 0;
};

}  // namespace modem
