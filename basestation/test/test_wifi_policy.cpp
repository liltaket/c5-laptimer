// When the base station's Wi-Fi is on (common/wifi_policy.cpp).
#include <stdio.h>

#include <initializer_list>

#include "wifi_policy.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace base;

int main() {
    // Auto: off on a computer, on from a charger once the grace time is over.
    CHECK(!wifiWanted(WifiMode::Auto, 0));
    CHECK(!wifiWanted(WifiMode::Auto, kUsbGraceMs - 1));
    CHECK(wifiWanted(WifiMode::Auto, kUsbGraceMs));
    CHECK(wifiWanted(WifiMode::On, 0) && wifiWanted(WifiMode::On, 100000));
    CHECK(!wifiWanted(WifiMode::Off, 0) && !wifiWanted(WifiMode::Off, 100000));

    WifiMode m = WifiMode::Off;
    CHECK(parseWifiMode("auto", &m) && m == WifiMode::Auto);
    CHECK(parseWifiMode("on", &m) && m == WifiMode::On);
    CHECK(parseWifiMode("off", &m) && m == WifiMode::Off);
    CHECK(!parseWifiMode("ON", &m) && !parseWifiMode("", &m) && m == WifiMode::Off);
    for (WifiMode x : {WifiMode::Auto, WifiMode::On, WifiMode::Off}) CHECK(parseWifiMode(wifiModeName(x), &m) && m == x);

    printf("test_wifi_policy: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
