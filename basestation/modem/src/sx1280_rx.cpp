#include "sx1280_rx.h"

#include <Arduino.h>
#include <SPI.h>
#include <string.h>

#include "board.h"
#include "elrs_air.h"

namespace {

// 80 MHz / 6. The chip takes 18 MHz with its clock high for 25 ns or more
// (table 9-1): 80 MHz / 5 would be high for just that, this is for 37.5 ns.
constexpr uint32_t kSpiHz = 13333333;
constexpr uint8_t kNop = 0x00;
// Data sheet, chapter 11.
constexpr uint8_t kSetStandby = 0x80, kSetRx = 0x82, kSetRfFrequency = 0x86, kSetPacketType = 0x8A,
                  kSetModulation = 0x8B, kSetPacketParams = 0x8C, kSetDioIrq = 0x8D, kSetBufferBase = 0x8F,
                  kSetRegulator = 0x96, kClearIrq = 0x97, kWriteRegister = 0x18, kReadRegister = 0x19, kReadBuffer = 0x1B;
constexpr uint8_t kStandbyRc = 0, kLoRa = 1, kDcDc = 1;
constexpr uint8_t kSf5 = 0x50, kBw800 = 0x18, kCrLongInterleaved46 = 0x06;
constexpr uint8_t kPreamble12 = 0x16;   // 6 x 2^1
constexpr uint8_t kImplicitHeader = 0x80, kNoCrc = 0x00, kIqStandard = 0x40, kIqInverted = 0x00;
constexpr uint16_t kRxDone = 1u << 1;
constexpr uint16_t kGainRegister = 0x0891, kSfRegister = 0x0925;
constexpr uint8_t kHighSensitivity = 0xC0, kSf5Setting = 0x1E;

uint32_t stepsOf(uint8_t channel) {   // of 52 MHz / 2^18
    return (uint32_t)((((uint64_t)elrs::channelHz(channel) << 18) + 26000000) / 52000000);
}

}  // namespace

void Sx1280Rx::pins() {
    pinMode(board::kReset, OUTPUT);
    digitalWrite(board::kReset, LOW);
    pinMode(board::kNss, OUTPUT);
    digitalWrite(board::kNss, HIGH);
    pinMode(board::kBusy, INPUT);
    pinMode(board::kDio1, INPUT);
    SPI.begin();
    SPI.beginTransaction(SPISettings(kSpiHz, MSBFIRST, SPI_MODE0));   // alone on the bus: for good
}

void Sx1280Rx::off() {
    digitalWrite(board::kReset, LOW);
    dead_ = true;
    channel_ = 0xFF;
}

void Sx1280Rx::release() {
    off();
    delay(1);
    pinMode(board::kReset, INPUT);
}

bool Sx1280Rx::ready(uint32_t ms) {
    if (dead_) return false;
    if (!digitalRead(board::kBusy)) return true;
    for (uint32_t from = micros(); digitalRead(board::kBusy);) {
        if (micros() - from <= ms * 1000) continue;
        dead_ = true;
        return false;
    }
    return true;
}

void Sx1280Rx::transfer(uint32_t* words, unsigned n) {
    digitalWrite(board::kNss, LOW);
    SPI.transferBytes(reinterpret_cast<uint8_t*>(words), reinterpret_cast<uint8_t*>(words), n);
    digitalWrite(board::kNss, HIGH);
}

template <class... B>
void Sx1280Rx::command(B... bytes) {
    if (!ready(kBusyMs)) return;
    const uint8_t b[] = {(uint8_t)bytes...};
    static_assert(sizeof b <= 12, "transfer's buffer");
    uint32_t words[3];   // SPI wants them aligned
    memcpy(words, b, sizeof b);
    transfer(words, sizeof b);
    delayMicroseconds(1);   // BUSY rises 0.2 us after the command (10.8)
}

uint8_t Sx1280Rx::readRegister(uint16_t address) {
    if (!ready(kBusyMs)) return 0;
    const uint8_t b[] = {kReadRegister, (uint8_t)(address >> 8), (uint8_t)address, kNop, kNop};
    uint32_t words[2];
    memcpy(words, b, sizeof b);
    transfer(words, sizeof b);
    return reinterpret_cast<uint8_t*>(words)[4];
}

bool Sx1280Rx::begin(bool invertIq) {
    off();
    delay(1);
    digitalWrite(board::kReset, HIGH);
    delay(2);   // BUSY is not up at once
    dead_ = false;
    if (!ready(kStartMs)) return false;
    command(kSetStandby, kStandbyRc);
    command(kSetRegulator, kDcDc);
    command(kSetPacketType, kLoRa);
    command(kSetBufferBase, 0, 0);
    command(kSetModulation, kSf5, kBw800, kCrLongInterleaved46);
    command(kWriteRegister, kSfRegister >> 8, kSfRegister & 0xFF, kSf5Setting);
    command(kSetPacketParams, kPreamble12, kImplicitHeader, elrs::kPacket, kNoCrc, invertIq ? kIqInverted : kIqStandard, 0, 0);
    command(kWriteRegister, kGainRegister >> 8, kGainRegister & 0xFF, readRegister(kGainRegister) | kHighSensitivity);
    command(kSetDioIrq, kRxDone >> 8, kRxDone & 0xFF, kRxDone >> 8, kRxDone & 0xFF, 0, 0, 0, 0);
    // Without a radio BUSY may read low all the same.
    if (readRegister(kSfRegister) != kSf5Setting) dead_ = true;
    return !dead_;
}

void Sx1280Rx::read(uint8_t out[8]) {
    memset(out, 0xFF, 8);   // no packet: its type is 3
    if (!ready(kBusyMs)) return;
    uint32_t words[3] = {kReadBuffer, 0, 0};   // the command, offset 0, a byte of nothing, the packet
    transfer(words, 11);
    memcpy(out, reinterpret_cast<uint8_t*>(words) + 3, 8);
}

void Sx1280Rx::standby() { command(kSetStandby, kStandbyRc); }

void Sx1280Rx::listen(uint8_t channel) {
    command(kClearIrq, 0xFF, 0xFF);   // first, as SetRx asks; DIO1 falls
    if (channel != channel_) {
        uint32_t steps = stepsOf(channel);
        command(kSetRfFrequency, steps >> 16, steps >> 8, steps);
        channel_ = channel;
    }
    command(kSetRx, 0, 0, 0);
}
