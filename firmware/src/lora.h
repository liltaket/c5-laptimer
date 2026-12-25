// The SX1281 2.4 GHz LoRa radio on the shared SPI bus (lora.cpp). It
// receives all the time and transmits only to answer a base station's poll
// (gate_link.h) and for the test asked for with POST /api/hw/test
// {"what":"lora_tx"}. Driver and transmit limits: sx1281.h; packet header:
// lora_packet.h.
#pragma once

#include <stdint.h>

#include "gate_link.h"
#include "hw_json.h"
#include "keeper.h"
#include "lora_air.h"

namespace lora {
// After eth::begin() (main.cpp says why): starts the LoRa task, which brings
// the chip up and serves it.
void begin();
// Instead of begin(), in update mode (ota_esp.h): the update's manifest kept
// for it. False if it does not check: then start normally.
bool beginUpdate(const uint8_t* manifest);
// From here on a LoRa task that hangs restarts the timer (the task watchdog,
// sdkconfig.defaults). Once the scan runs, which lends it the CPU;
// beginUpdate() does it by itself.
void watch();
// A pass for the base station, from the scan task (laprf::Core::onPass):
// never blocks.
void pass(uint8_t slot0Based, uint64_t peakMonoUs, uint16_t peak, uint16_t mhz);
// The passes of this start that are kept for a base station (gate_link.h):
// the number of the next one (from 1; 0 comes after 65535), and one of them,
// false once it is no longer kept. Any task.
uint16_t nextPass();
bool keptPass(uint16_t id, gate::Pass* out);
// Whether a base station has asked something and been answered since. Any task.
bool heardWithin(uint32_t ms);
// Whether somebody borrows the timer (keeper.h). Any task.
bool lent();
void snapshot(hw::Lora& out);

// Being paired (keeper.h), for the page and the lights. Never the key.
struct Paired {
    pairing::Keeper::Is is = pairing::Keeper::Is::Unowned;
    pairing::Keeper::Look look = pairing::Keeper::Look::None;
    pairing::Row row;         // with Look::Row
    char owner[pairing::kOwnerBytes + 1] = "", borrower[pairing::kOwnerBytes + 1] = "";
    bool kept = false, lent = false;
    unsigned made = 0;   // pairs since the start
    uint32_t id = 0, khz = 0;   // khz: where the radio is
    uint32_t openLeftMs = 0, rowLeftMs = 0;
};
// False, and out as it starts, while the radio's task is not up.
bool paired(Paired& out);
// From the timer's own page (keeper.h: openUp, shut, keep, remove). Null, or
// why not.
enum class Pair : uint8_t { Open, Close, Keep, Remove };
const char* pairFromPage(Pair what);

struct TxTest {
    bool ok = false;
    int sent = 0, txDone = 0;
    const char* error = nullptr;
};
// Five short test packets at -18 dBm, then back to receiving. Blocks about
// half a second. Polls from a base station wait meanwhile.
TxTest txTest();
}  // namespace lora
