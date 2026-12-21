// Firmware updates over the gate link on the board (ota_device.h holds the
// logic): the app slots, the manifest kept in NVS for the start into update
// mode, the restart, and whether an update may start.
//
// Update mode is a start of its own: main.cpp finds the kept manifest
// before anything else and runs only the power guard and the LoRa task,
// which leaves the memory for the inflater, its window and the pieces.
// The scan task never starts there, so neither does rest (rest.h, driven
// only from timing::step): nothing sleeps the radios or the GPS during an
// update. In a normal start an update only begins (it restarts at once) or
// is kept at the end.
#pragma once

#include <stdint.h>

#include "ota_device.h"

namespace otaesp {

// The manifest kept for update mode, taken: false if there is none. It is
// erased as it is read, so a start that fails in update mode is a normal
// one next time.
bool takeManifest(uint8_t (&raw)[ota::kManifestBytes]);

// The board's ota::Platform. waiting: passes the base station has not
// confirmed (an update waits for them).
ota::Platform& platform(unsigned (*waiting)());

// The base station kept the running image (kCmdOtaConfirm): the boot policy
// confirms it (eth.cpp).
bool linkConfirmed();

// A restart the update asked for (ota::Platform::restart), carried out:
// the LoRa task calls it once its reply is on the air.
void restartIfAsked();

}  // namespace otaesp
