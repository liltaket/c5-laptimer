// Power saving settings (hw::SavingSettings), kept in NVS. Read by rest.cpp
// and eth.cpp; set from the web page (POST /api/cmd cmd=saving).
#pragma once

#include "hw_json.h"

namespace saving {
void begin();   // loads them; before rest or Ethernet read them
// Any task, never blocks long.
hw::SavingSettings get();
// In force at once, and saved; false if out of range (saving_logic.h). A
// failed save is logged: the settings stay in force until the next start.
bool set(const hw::SavingSettings& s);
}  // namespace saving
