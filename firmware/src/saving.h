// Power saving settings (hw::SavingSettings), kept in NVS. Read by rest.cpp
// and eth.cpp; set from the web page (POST /api/cmd cmd=saving).
#pragma once

#include "hw_json.h"

namespace saving {
void begin();   // loads them; before rest or Ethernet read them
// Any task, never blocks long.
hw::SavingSettings get();
// In force at once, and saved by the next poll(): no flash write here, as
// the LoRa task calls it too. False only if out of range (saving_logic.h).
bool set(const hw::SavingSettings& s);
// Periph task, every 2 s: saves what set() changed. A failed save is logged
// and tried again; the settings stay in force meanwhile.
void poll();
}  // namespace saving
