// Minimal SX1281 LoRa driver for a board where the chip feeds an AT2401C
// front end. The front end takes at most +5 dBm on its input (absolute
// maximum, datasheet DS-AT2401C V2.0) and the SX1281 can put out +13 dBm, so
// every transmit goes through the limits here. kMaxTxDbm keeps the front
// end 9 dB under its input limit; what the link may radiate is lower still
// (lora_air.h: kMaxEirpDbm, used in lora.cpp).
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
constexpr int kFrontEndGainDb = 22;   // the AT2401C's transmit gain

// At the top of the band, where little else is: at 2440 MHz, under three
// access points on channel 7, about one poll in five was lost; at 2479 MHz
// none in 600. 2482 MHz is also clear of Bluetooth's advertising channel at
// 2480 MHz, which every phone and computer near the base station uses, and
// of ExpressLRS's highest channel (2479.4 MHz): the base station's noise
// readings, median of the highest per half second, went from -98 to -104 dBm
// with the modem next to a laptop. 1.3 MHz from the band edge at 406 kHz
// wide. The base station's modem gets it from here too.
constexpr uint32_t kFrequencyHz = 2482000000u;
// What the base station's modem frame carries (modem_frame.h: its kRx adds
// two bytes). The gate link's own packets stay short (gate_link.h:
// kLongestReply); firmware updates fill it (ota_proto.h).
constexpr size_t kMaxPayload = 253;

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
    // The centre in kHz (kFrequencyHz unless set), used from then on too.
    // Outside the band with the modulation set, nothing starts.
    void setKhz(uint32_t khz) { khz_ = khz; }
    uint32_t khz() const { return khz_; }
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
    // After startReceive(), without waiting: 1 a packet is in out, 0 nothing
    // (yet), -1 the chip did not answer (error()). A packet with a bad CRC or
    // header is dropped and counted. A header error may also be noise taken
    // for a packet.
    int pollReceive(Packet& out);
    // After startReceive(): whether the chip still receives. A chip that
    // reset itself answers as before but sits in standby, deaf. False:
    // begin again (error()).
    bool receiving();
    // What a chip that hears nothing says of itself, for the log: its status
    // byte, IRQ flags, and the registers that only a reset puts back.
    struct State {
        uint8_t status = 0, sfConfig = 0, freqCorrection = 0;
        uint16_t irq = 0, syncWord = 0;
    };
    bool state(State* out);
    uint32_t crcErrors() const { return crcErrors_; }
    uint32_t headerErrors() const { return headerErrors_; }
    uint32_t badPackets() const { return crcErrors_ + headerErrors_; }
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
    uint32_t crcErrors_ = 0, headerErrors_ = 0;
    air::Modulation modulation_ = air::kModulation;
    uint32_t khz_ = kFrequencyHz / 1000;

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
