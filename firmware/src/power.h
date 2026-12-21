// BQ25895 charger and PoE sense (power.cpp); data model and cut-off in
// power_logic.h.
#pragma once

#include <stddef.h>

#include "hw_json.h"

namespace power {
void begin();
void poll();   // periph task, every 2 s: limits, a reading, the cut-off
void snapshot(hw::Power& out);
// Running from the battery for sure: the charger says so and the PoE sense
// sees no PoE. Unknown counts as outside power, so power saving that hangs
// on this (the Ethernet PHY, rest) stays off.
bool batteryOnly();
hw::PowerSettings getSettings();
// In force at the next poll, and saved; false if out of range
// (powerlogic::valid, after rounding to the charger's steps).
bool setSettings(const hw::PowerSettings& s);
// Turns the timer off within about 17 s (ship mode); false if it is not
// running from its battery. Plugging in power turns it on again.
bool turnOff();
float poeVolts();
// Deep sleep (rest.cpp): no transfer with the charger under way while the
// chip light-sleeps. False if one does not end within waitMs; else endNap()
// after the nap.
bool holdForNap(int waitMs);
void endNap();
size_t describe(char* out, size_t cap);
}  // namespace power
