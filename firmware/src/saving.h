// Power saving settings (hw::SavingSettings), kept in NVS. Read by rest.cpp
// and eth.cpp; set from the web page (POST /api/cmd cmd=saving).
#pragma once

#include "hw_json.h"

namespace saving {
void begin();   // loads them; before rest or Ethernet read them
// Any task, never blocks long.
hw::SavingSettings get();
// In force at once, and saved; false if out of range (saving_logic.h) or
// not saved.
bool set(const hw::SavingSettings& s);
}  // namespace saving
