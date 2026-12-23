// What the board's two modes share: the modem (main.cpp) and the one that
// follows a handset (follow_mode.h).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace board {

// The receiver's pins (its ExpressLRS hardware layout).
constexpr int kNss = 15, kDio1 = 4, kReset = 2, kBusy = 5;
constexpr int kRxEn = 9, kTxEn = 10;
constexpr int kLed = 16;
constexpr char kVersion[] = "c5-gate-modem 7";   // 7: also follows a handset, for simulators (sim_frame.h)

// A frame to the base station.
void send(uint8_t type, const uint8_t* data, size_t n);

}  // namespace board
