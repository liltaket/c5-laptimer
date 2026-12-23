#include "wifi_policy.h"

#include <string.h>

#include <initializer_list>

namespace base {

const char* wifiModeName(WifiMode m) {
    switch (m) {
    case WifiMode::On: return "on";
    case WifiMode::Off: return "off";
    default: return "auto";
    }
}

bool parseWifiMode(const char* text, WifiMode* out) {
    for (WifiMode m : {WifiMode::Auto, WifiMode::On, WifiMode::Off}) {
        if (!strcmp(text, wifiModeName(m))) {
            *out = m;
            return true;
        }
    }
    return false;
}

bool wifiWanted(WifiMode m, uint32_t noComputerMs, bool simulator) {
    if (simulator) return false;
    if (m == WifiMode::On) return true;
    if (m == WifiMode::Off) return false;
    return noComputerMs >= kUsbGraceMs;
}

}  // namespace base
