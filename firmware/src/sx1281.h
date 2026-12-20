// Minimal SX1281 LoRa driver for a board where the chip feeds an AT2401C
// front end. The front end takes at most +5 dBm on its input (absolute
// maximum, datasheet DS-AT2401C V2.0) and the SX1281 can put out +13 dBm, so
// every transmit goes through the limits here. With its 22 dB of gain,
// -4 dBm in gives about +18 dBm out: under the 20 dBm EIRP that 2.4 GHz
// allows in Europe with a small antenna, and 9 dB under the input limit.
//
// No ESP-IDF in this file: the PC tests drive this exact code
// (test/test_lora.cpp). From the board test firmware
// (test-firmware/src/sx1281.cpp at commit 2b05d58), with a receive poll for a task that must
// not wait, and a power request outside the limits refused instead of
// clamped.
//
//  - kMaxTxDbm is a hard ceiling, applied again where the command is built.
//  - SetTx, SetTxParams and TXEN are used only inside transmit().
//  - The continuous-wave, continuous-preamble and auto-TX commands are
//    refused.
//  - transmit() needs arm() first; arm() is used up by one call.
//  - TXEN and RXEN are never high together, and both are low afterwards.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "lora_air.h"

namespace sx {

constexpr int kMinTxDbm = -18;      // lowest the SX1281 can do
constexpr int kMaxTxDbm = -4;       // 9 dB under the front end's +5 dBm limit
static_assert(kMaxTxDbm <= -4, "keep at least 9 dB margin to the front end's input limit");

// Above Wi-Fi channel 11 (2472 MHz with a 40 MHz channel), where Wi-Fi in
// Europe seldom is: at 2440 MHz, under three access points on channel 7,
// about one poll in five was lost; here none in 600. The base station's
// modem gets it from here too.
constexpr uint32_t kFrequencyHz = 2479000000u;
constexpr size_t kMaxPayload = 40;

// The power transmit() accepts; anything else is refused, not clamped.
constexpr bool txPowerAllowed(int dbm) { return dbm >= kMinTxDbm && dbm <= kMaxTxDbm; }

class Hal {
public:
    virtual ~Hal() {}
    // One transaction with NSS held low. rx may be null.
    virtual bool transfer(const uint8_t* tx, uint8_t* rx, size_t n) = 0;
    virtual bool busy() = 0;
    virtual bool dio1() = 0;
    virtual void nreset(bool level) = 0;
    virtual void txen(bool level) = 0;
    virtual void rxen(bool level) = 0;
    virtual void delayMs(uint32_t ms) = 0;
    virtual uint32_t millis() = 0;
};

struct TxResult {
    bool txDone = false;    // the chip reported TxDone
    bool dio1Seen = false;  // and the DIO1 wire followed
    int dbm = 0;            // the power actually programmed
    uint32_t ms = 0;
};

struct Packet {
    uint8_t data[kMaxPayload];
    uint8_t len = 0;
    float rssiDbm = 0;
    float snrDb = 0;
};

class Radio {
public:
    explicit Radio(Hal& hal) : hal_(hal) {}

    // The modulation (air::kModulation unless set), used from the next
    // begin(), receive or transmit on. False, and unchanged, if invalid.
    bool setModulation(const air::Modulation& m);
    const air::Modulation& modulation() const { return modulation_; }
    // Reset, check the SPI link by writing and reading back a register, and
    // configure LoRa. Leaves the chip in standby with the front end off.
    bool begin();
    // Front end off and the chip reset to idle.
    void powerDown();
    const char* error() const { return error_; }
    uint16_t firmwareVersion() const { return fwVersion_; }

    // Receive. lnaOn drives RXEN; off is only for comparing the two.
    bool startReceive(bool lnaOn);
    bool rssi(float* dbm);
    // After startReceive(). False if nothing good arrived in time.
    bool receive(Packet& out, uint32_t timeoutMs);
    // After startReceive(), without waiting: 1 a packet is in out, 0 nothing
    // (yet), -1 the chip did not answer (error()). A packet with a bad CRC or
    // header is dropped and counted.
    int pollReceive(Packet& out);
    uint32_t badPackets() const { return badPackets_; }
    bool ready() const { return ready_; }
    void standby();

    // One packet at dbm (kMinTxDbm..kMaxTxDbm). Ends in standby with the
    // front end off; the caller starts receiving again.
    void arm() { armed_ = true; }
    bool transmit(const uint8_t* data, size_t n, int dbm, TxResult& result);

private:
    Hal& hal_;
    const char* error_ = "";
    uint16_t fwVersion_ = 0;
    bool armed_ = false;
    bool inTransmit_ = false;
    bool ready_ = false;
    uint32_t badPackets_ = 0;
    air::Modulation modulation_ = air::kModulation;

    bool fail(const char* why);
    bool waitBusy();
    bool command(const uint8_t* tx, size_t n, uint8_t* rx = nullptr);
    bool statusOk();
    bool answered(uint8_t status);
    bool writeRegister(uint16_t addr, uint8_t value);
    bool readRegister(uint16_t addr, uint8_t* value);
    bool irqStatus(uint16_t* irq);
    bool clearIrq();
    bool configure(uint8_t payloadLen);
};

}  // namespace sx
