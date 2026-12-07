// GPIO map of the C5 lap timer board (ESP32-C5HF4). docs/PINMAP.md.
#pragma once

namespace board {

// Shared SPI bus: W5500 Ethernet and SX1281.
constexpr int kSpiSck = 6, kSpiMosi = 7, kSpiMiso = 2;

constexpr int kEthCs = 10, kEthInt = 8, kEthRst = 9;

constexpr int kLoraNss = 23, kLoraBusy = 24, kLoraDio1 = 25, kLoraNrst = 26;
// AT2401C front end behind the SX1281. Both low = off. Never both high.
constexpr int kLoraTxen = 4, kLoraRxen = 5;

constexpr int kLedData = 3;   // WS2812B chain
constexpr int kLedCount = 17;
constexpr int kBuzzer = 12;

constexpr int kI2cSda = 11, kI2cScl = 28;   // BQ25895 charger

constexpr int kGpsTx = 15;    // ESP -> GPS RXD
constexpr int kGpsRx = 27;    // GPS TXD -> ESP
constexpr int kGpsPps = 0;

constexpr int kVinSense = 1;  // ADC1 channel 0, PoE input through 200k/10k
constexpr float kVinDivider = 21.0f;

}  // namespace board
