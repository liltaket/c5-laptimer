// The base station's stored number, and with it its address and names
// (common/dongle_number.h).
#pragma once

#include "dongle_number.h"

namespace ownNumber {

// Before the core starts USB, which carries the name (sim_usb.cpp), with NVS up.
void begin();
uint8_t get();
const nr::Names& names();
// For the next start. False: it could not be stored.
bool keep(uint8_t number);

}  // namespace ownNumber
