// The receiver's pins (its ExpressLRS hardware layout), as in src/main.cpp.
#pragma once

namespace board {
constexpr int kNss = 15, kDio1 = 4, kReset = 2, kBusy = 5;
constexpr int kRxEn = 9, kTxEn = 10;
constexpr int kLed = 16;
}  // namespace board
