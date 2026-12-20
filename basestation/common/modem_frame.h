// Frames on the UART between the base station (ESP32-S3) and its LoRa modem
// (the ESP8285 + SX1280 receiver board, modem/):
//
//   kSync, type, length, data (length bytes), CRC-8 (poly 0xD5) of type,
//   length and data
//
// Base -> modem: kTx (a LoRa packet to send), kHello (the modem answers with
// kInfo), kBootloader (reboot into the ESP8285 ROM loader, to flash it).
// Modem -> base: kRx (RSSI dBm int8, SNR in quarter dB int8, the packet),
// kTxDone (1 sent, 0 failed), kInfo (a short text: version and radio state).
//
// The modem's boot messages and any noise between frames are skipped: a frame
// comes in one burst, so a pause of kGapMs inside one starts the search for
// the next sync byte again (noise may hold one). No Arduino here:
// test/test_modem_frame.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace modem {

constexpr uint8_t kSync = 0xA5;
constexpr size_t kMaxData = 64;
constexpr size_t kMaxFrame = 4 + kMaxData;
constexpr uint32_t kGapMs = 3;
constexpr uint32_t kBaud = 420000;   // what the receiver's ExpressLRS used; its bootloader command works at it

enum Type : uint8_t {
    kTx = 0x01,
    kHello = 0x02,
    kBootloader = 0x7F,
    kRx = 0x81,
    kTxDone = 0x82,
    kInfo = 0x83,
};

uint8_t crc8(const uint8_t* data, size_t n, uint8_t crc = 0);
// The whole frame into out; 0 if n is over kMaxData or cap is too small.
size_t encode(uint8_t type, const uint8_t* data, size_t n, uint8_t* out, size_t cap);

class Parser {
public:
    // True when b completed a good frame: then type() and data() hold it
    // until the next feed(). nowMs: when b arrived.
    bool feed(uint8_t b, uint32_t nowMs);
    uint8_t type() const { return type_; }
    const uint8_t* data() const { return data_; }
    size_t size() const { return len_; }
    uint32_t badFrames() const { return bad_; }

private:
    enum State : uint8_t { kWaitSync, kType, kLength, kData, kCrc };
    State state_ = kWaitSync;
    uint8_t type_ = 0, len_ = 0, got_ = 0;
    uint32_t lastMs_ = 0;
    uint8_t data_[kMaxData] = {};
    uint32_t bad_ = 0;
};

}  // namespace modem
