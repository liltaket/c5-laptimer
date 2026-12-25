#include "sx1281.h"

#include <string.h>

namespace sx {
namespace {

enum : uint8_t {
    kGetPacketType = 0x03,
    kGetIrqStatus = 0x15,
    kGetRxBufferStatus = 0x17,
    kWriteRegister = 0x18,
    kReadRegister = 0x19,
    kWriteBuffer = 0x1A,
    kReadBuffer = 0x1B,
    kGetPacketStatus = 0x1D,
    kGetRssiInst = 0x1F,
    kSetStandby = 0x80,
    kSetRx = 0x82,
    kSetTx = 0x83,
    kSetRfFrequency = 0x86,
    kSetPacketType = 0x8A,
    kSetModulationParams = 0x8B,
    kSetPacketParams = 0x8C,
    kSetDioIrqParams = 0x8D,
    kSetTxParams = 0x8E,
    kSetBufferBaseAddress = 0x8F,
    kSetRegulatorMode = 0x96,
    kClearIrqStatus = 0x97,
    kSetAutoTx = 0x98,
    kGetStatus = 0xC0,
    kSetTxContinuousWave = 0xD1,
    kSetTxContinuousPreamble = 0xD2,
};

constexpr uint16_t kIrqTxDone = 0x0001, kIrqRxDone = 0x0002, kIrqHeaderError = 0x0020,
                   kIrqCrcError = 0x0040, kIrqTimeout = 0x4000;
constexpr uint16_t kRegFirmwareVersion = 0x0153;
constexpr uint16_t kRegSfConfig = 0x0925, kRegFreqErrorCorrection = 0x093C;
constexpr uint16_t kRegSyncWordLsb = 0x0945;   // written and read back as the link test

constexpr uint8_t kStandbyRc = 0x00;
constexpr uint8_t kModeRx = 5;                 // in the status byte's top three bits
constexpr uint8_t kRegulatorLdo = 0x00;        // DCC_SW is not connected on this board
constexpr uint8_t kPacketLora = 0x01;
constexpr uint8_t kCr45 = 0x01;
constexpr uint8_t kRamp20us = 0xE0;
constexpr uint8_t kTimeBase1ms = 0x02;
constexpr uint32_t kTxMarginMs = 50;           // past the airtime, the chip stops transmitting by itself
constexpr uint32_t kBusyTimeoutMs = 50;

}  // namespace

bool Radio::fail(const char* why) {
    error_ = why;
    return false;
}

bool Radio::waitBusy() {
    uint32_t t0 = hal_.millis();
    while (hal_.busy()) {
        if (hal_.millis() - t0 > kBusyTimeoutMs) return fail("BUSY stuck high");
        hal_.delayMs(1);
    }
    return true;
}

// Every byte to the chip passes here.
bool Radio::command(const uint8_t* tx, size_t n, uint8_t* rx) {
    uint8_t op = tx[0];
    if (op == kSetTxContinuousWave || op == kSetTxContinuousPreamble || op == kSetAutoTx)
        return fail("transmit mode not allowed");
    if ((op == kSetTx || op == kSetTxParams) && !inTransmit_) return fail("transmit outside transmit()");
    if (op == kSetTxParams && (n < 2 || tx[1] > (uint8_t)(kMaxTxDbm - kMinTxDbm)))
        return fail("transmit power above the limit");
    if (!waitBusy()) return false;
    if (!hal_.transfer(tx, rx, n)) return fail("SPI transfer failed");
    return waitBusy();
}

// The chip answers GetStatus with its mode and the last command's result.
bool Radio::statusOk() {
    const uint8_t tx[2] = {kGetStatus, 0};
    uint8_t rx[2] = {};
    if (!command(tx, 2, rx)) return false;
    uint8_t s = rx[0];
    if (s == 0x00 || s == 0xFF) return fail("no answer on SPI");
    uint8_t cmd = (s >> 2) & 0x07;
    if (cmd == 3 || cmd == 4 || cmd == 5) return fail("the chip rejected a command");
    return true;
}

bool Radio::writeRegister(uint16_t addr, uint8_t value) {
    const uint8_t tx[4] = {kWriteRegister, (uint8_t)(addr >> 8), (uint8_t)addr, value};
    return command(tx, sizeof tx);
}

bool Radio::readRegister(uint16_t addr, uint8_t* value) {
    const uint8_t tx[5] = {kReadRegister, (uint8_t)(addr >> 8), (uint8_t)addr, 0, 0};
    uint8_t rx[5] = {};
    if (!command(tx, sizeof tx, rx)) return false;
    *value = rx[4];
    return true;
}

// The chip sends its status with every byte: all ones or all zeros means
// nothing drove MISO.
bool Radio::answered(uint8_t status) { return status != 0x00 && status != 0xFF ? true : fail("no answer on SPI"); }

bool Radio::irqStatus(uint16_t* irq) {
    const uint8_t tx[4] = {kGetIrqStatus, 0, 0, 0};
    uint8_t rx[4] = {};
    if (!command(tx, sizeof tx, rx) || !answered(rx[1])) return false;
    *irq = (uint16_t)((rx[2] << 8) | rx[3]);
    return true;
}

bool Radio::clearIrq() {
    const uint8_t tx[3] = {kClearIrqStatus, 0xFF, 0xFF};
    return command(tx, sizeof tx);
}

// SetModulationParams' bandwidth codes, and register 0x925 after it, which
// the datasheet (14.47) gives per spreading factor.
uint8_t bandwidthCode(uint32_t hz) {
    return hz == 1625000 ? 0x0A : hz == 812500 ? 0x18 : hz == 406250 ? 0x26 : 0x34;
}
uint8_t sfConfig(uint8_t sf) { return sf <= 6 ? 0x1E : sf <= 8 ? 0x37 : 0x32; }

bool Radio::setModulation(const air::Modulation& m) {
    if (!air::valid(m)) return fail("modulation not supported");
    modulation_ = m;
    return true;
}

bool Radio::configure(uint8_t payloadLen) {
    if (!air::inBand(khz_, modulation_)) return fail("frequency outside the band");
    const uint8_t stdby[] = {kSetStandby, kStandbyRc};
    const uint8_t reg[] = {kSetRegulatorMode, kRegulatorLdo};
    const uint8_t type[] = {kSetPacketType, kPacketLora};
    uint32_t steps = (uint32_t)((((uint64_t)khz_ * 1000) << 18) / 52000000u);
    const uint8_t freq[] = {kSetRfFrequency, (uint8_t)(steps >> 16), (uint8_t)(steps >> 8), (uint8_t)steps};
    const uint8_t base[] = {kSetBufferBaseAddress, 0x80, 0x00};
    const uint8_t mod[] = {kSetModulationParams, (uint8_t)(modulation_.sf << 4), bandwidthCode(modulation_.bwHz),
                           kCr45};
    // The preamble, explicit header, CRC on, standard IQ.
    static_assert(air::kPreambleSymbols == 12, "the preamble code below is 12 symbols");
    const uint8_t pkt[] = {kSetPacketParams, 0x0C, 0x00, payloadLen, 0x20, 0x40, 0x00, 0x00};
    if (!command(stdby, sizeof stdby) || !command(reg, sizeof reg) || !command(type, sizeof type) ||
        !command(freq, sizeof freq) || !command(base, sizeof base) || !command(mod, sizeof mod) ||
        !writeRegister(kRegSfConfig, sfConfig(modulation_.sf)))
        return false;
    uint8_t fec = 0;
    if (!readRegister(kRegFreqErrorCorrection, &fec) || !writeRegister(kRegFreqErrorCorrection, fec | 0x01))
        return false;
    return command(pkt, sizeof pkt) && statusOk();
}

bool Radio::begin() {
    error_ = "";
    ready_ = false;
    armed_ = false;
    hal_.txen(false);
    hal_.rxen(false);
    hal_.nreset(false);
    hal_.delayMs(2);
    hal_.nreset(true);
    hal_.delayMs(5);
    if (!waitBusy()) return false;
    const uint8_t stdby[] = {kSetStandby, kStandbyRc};
    if (!command(stdby, sizeof stdby) || !statusOk()) return false;

    uint8_t hi = 0, lo = 0;
    if (!readRegister(kRegFirmwareVersion, &hi) || !readRegister(kRegFirmwareVersion + 1, &lo)) return false;
    fwVersion_ = (uint16_t)((hi << 8) | lo);

    const uint8_t type[] = {kSetPacketType, kPacketLora};
    if (!command(type, sizeof type)) return false;
    uint8_t original = 0;
    if (!readRegister(kRegSyncWordLsb, &original)) return false;
    const uint8_t patterns[] = {0x5A, 0xA5};
    for (uint8_t pattern : patterns) {
        uint8_t back = 0;
        if (!writeRegister(kRegSyncWordLsb, pattern) || !readRegister(kRegSyncWordLsb, &back)) return false;
        if (back != pattern) return fail("register readback differs");
    }
    if (!writeRegister(kRegSyncWordLsb, original)) return false;
    if (!configure(kMaxPayload)) return false;
    ready_ = true;
    return true;
}

void Radio::powerDown() {
    hal_.txen(false);
    hal_.rxen(false);
    // A reset pulse, not a held reset: the chip shares MISO with Ethernet.
    hal_.nreset(false);
    hal_.delayMs(2);
    hal_.nreset(true);
    ready_ = false;
    armed_ = false;
}

void Radio::standby() {
    hal_.txen(false);
    hal_.rxen(false);
    const uint8_t stdby[] = {kSetStandby, kStandbyRc};
    command(stdby, sizeof stdby);
}

bool Radio::startReceive(bool lnaOn) {
    if (!ready_) return fail("radio not started");
    hal_.txen(false);
    // DIO1 on RxDone and on a header error, which has no RxDone after it:
    // served at once, it is not still set when the next packet comes.
    const uint8_t irq[] = {kSetDioIrqParams, 0x40, 0x62, 0x00, 0x22, 0, 0, 0, 0};
    if (!configure(kMaxPayload) || !command(irq, sizeof irq) || !clearIrq()) return false;
    hal_.rxen(lnaOn);
    const uint8_t rx[] = {kSetRx, kTimeBase1ms, 0xFF, 0xFF};   // continuous
    return command(rx, sizeof rx);
}

bool Radio::rssi(float* dbm) {
    const uint8_t tx[3] = {kGetRssiInst, 0, 0};
    uint8_t rx[3] = {};
    if (!command(tx, sizeof tx, rx) || !answered(rx[1])) return false;
    *dbm = -(float)rx[2] / 2.0f;
    return true;
}

bool Radio::receiving() {
    if (!ready_) return fail("radio not started");
    const uint8_t tx[2] = {kGetStatus, 0};
    uint8_t rx[2] = {};
    if (!command(tx, sizeof tx, rx) || !answered(rx[0])) return false;
    return rx[0] >> 5 == kModeRx ? true : fail("stopped receiving by itself");
}

bool Radio::state(State* out) {
    const uint8_t tx[2] = {kGetStatus, 0};
    uint8_t rx[2] = {}, hi = 0, lo = 0;
    if (!command(tx, sizeof tx, rx) || !answered(rx[0]) || !irqStatus(&out->irq) || !readRegister(kRegSfConfig, &out->sfConfig) ||
        !readRegister(kRegFreqErrorCorrection, &out->freqCorrection) || !readRegister(kRegSyncWordLsb - 1, &hi) || !readRegister(kRegSyncWordLsb, &lo))
        return false;
    out->status = rx[0];
    out->syncWord = (uint16_t)(hi << 8 | lo);
    return true;
}

int Radio::pollReceive(Packet& out) {
    if (!ready_) {
        fail("radio not started");
        return -1;
    }
    uint16_t irq = 0;
    if (!irqStatus(&irq)) return -1;
    // A header error ends its packet: with RxDone, it is from before this
    // packet, which its CRC alone judges.
    if (irq & kIrqHeaderError) ++headerErrors_;
    if (!(irq & kIrqRxDone)) return irq & kIrqHeaderError ? (clearIrq() ? 0 : -1) : 0;
    if (irq & kIrqCrcError) {
        ++crcErrors_;
        return clearIrq() ? 0 : -1;
    }
    const uint8_t bs[4] = {kGetRxBufferStatus, 0, 0, 0};
    uint8_t bsr[4] = {};
    const uint8_t ps[7] = {kGetPacketStatus, 0, 0, 0, 0, 0, 0};
    uint8_t psr[7] = {};
    if (!command(bs, sizeof bs, bsr) || !command(ps, sizeof ps, psr)) return -1;
    out.len = bsr[2] > kMaxPayload ? (uint8_t)kMaxPayload : bsr[2];
    uint8_t tx[3 + kMaxPayload] = {kReadBuffer, bsr[3], 0};
    uint8_t rx[3 + kMaxPayload] = {};
    if (!command(tx, 3 + out.len, rx)) return -1;
    memcpy(out.data, rx + 3, out.len);
    out.snrDb = (float)(int8_t)psr[3] / 4.0f;
    out.rssiDbm = -(float)psr[2] / 2.0f;
    if (out.snrDb <= 0) out.rssiDbm += out.snrDb;
    return clearIrq() ? 1 : -1;
}

bool Radio::transmit(const uint8_t* data, size_t n, int dbm, TxResult& result) {
    result = TxResult();
    bool armed = armed_;
    armed_ = false;
    if (!armed) return fail("not armed");
    if (!ready_) return fail("radio not started");
    if (n == 0 || n > kMaxPayload) return fail("bad payload length");
    if (!txPowerAllowed(dbm)) return fail("transmit power outside the limits");
    error_ = "";
    hal_.txen(false);
    hal_.rxen(false);
    if (!configure((uint8_t)n)) return false;

    uint8_t buf[2 + kMaxPayload] = {kWriteBuffer, 0x80};
    memcpy(buf + 2, data, n);
    const uint8_t irq[] = {kSetDioIrqParams, 0x40, 0x01, 0x40, 0x01, 0, 0, 0, 0};
    if (!command(buf, 2 + n) || !command(irq, sizeof irq) || !clearIrq()) return false;
    if (hal_.dio1()) return fail("DIO1 high before transmitting");

    result.dbm = dbm;
    inTransmit_ = true;
    const uint8_t power[] = {kSetTxParams, (uint8_t)(result.dbm - kMinTxDbm), kRamp20us};
    const uint32_t timeoutMs = air::airtimeUs(modulation_, n) / 1000 + kTxMarginMs;
    const uint8_t tx[] = {kSetTx, kTimeBase1ms, (uint8_t)(timeoutMs >> 8), (uint8_t)timeoutMs};
    // Without a confirmed power setting the chip could use any power, so the
    // front end stays off and nothing is sent.
    bool ok = command(power, sizeof power) && statusOk();
    if (ok) {
        hal_.txen(true);
        uint32_t t0 = hal_.millis();
        ok = command(tx, sizeof tx);
        while (ok) {
            uint16_t flags = 0;
            bool wire = hal_.dio1();
            ok = irqStatus(&flags);
            if (!ok) break;
            if (flags & kIrqTxDone) {
                result.txDone = true;
                result.dio1Seen = wire || hal_.dio1();
                result.ms = hal_.millis() - t0;
                break;
            }
            if ((flags & kIrqTimeout) || hal_.millis() - t0 > timeoutMs + kTxMarginMs) {
                ok = fail("no TxDone");
                break;
            }
            hal_.delayMs(1);
        }
        hal_.txen(false);
    }
    inTransmit_ = false;
    if (!ok) {
        const char* why = error_;
        powerDown();   // a chip in an unknown state is reset
        return fail(why);
    }
    clearIrq();
    standby();
    return result.txDone;
}

}  // namespace sx
