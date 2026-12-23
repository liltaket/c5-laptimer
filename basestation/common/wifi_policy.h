// When the base station's own Wi-Fi network is on. Auto, the default: off
// while a computer has the USB port (the page then goes over USB), on when
// none has had it for kUsbGraceMs, as on a phone charger or a power bank,
// which never take the port. On and Off are as named; with Off the base
// station is reachable over USB only. While it is a simulator's controller
// the network is off whatever the mode: the sticks come on the same band, and
// that is turned on and off over USB. No Arduino here:
// test/test_wifi_policy.cpp.
#pragma once

#include <stdint.h>

namespace base {

enum class WifiMode : uint8_t { Auto = 0, On = 1, Off = 2 };

constexpr uint32_t kUsbGraceMs = 3000;   // a computer takes the port about a second after power-up

const char* wifiModeName(WifiMode m);
// "auto", "on" or "off"; false for anything else.
bool parseWifiMode(const char* text, WifiMode* out);
// noComputerMs: how long no computer has had the USB port (0 while one has).
bool wifiWanted(WifiMode m, uint32_t noComputerMs, bool simulator);

}  // namespace base
