// The SX1281 2.4 GHz LoRa radio on the shared SPI bus (lora.cpp). It
// receives all the time and transmits only to answer a base station's poll
// (gate_link.h) and for the test asked for with POST /api/hw/test
// {"what":"lora_tx"}. Driver and transmit limits: sx1281.h; packet header:
// lora_packet.h.
#pragma once

#include <stdint.h>

#include "hw_json.h"
#include "lora_air.h"

#ifndef C5LT_LORA_TX
#define C5LT_LORA_TX 1   // 0: a build that can never transmit
#endif

namespace lora {
constexpr int kFreqMhz = 2482;
// After eth::begin() (main.cpp says why): starts the LoRa task, which brings
// the chip up and serves it.
void begin();
// Instead of begin(), in update mode (ota_esp.h): the update's manifest kept
// for it. False if it does not check: then start normally.
bool beginUpdate(const uint8_t* manifest);
// A pass for the base station, from the scan task (laprf::Core::onPass):
// never blocks.
void pass(uint8_t slot0Based, uint64_t peakMonoUs, uint16_t peak);
void snapshot(hw::Lora& out);
// Deep sleep (rest.cpp): the radio's lock, so no SPI transfer is under way
// while the chip light-sleeps. False if not had within waitMs; else endNap()
// after the nap, which also serves the radio at once: a packet that woke the
// chip leaves DIO1 high, so no edge comes.
bool holdForNap(int waitMs);
void endNap();

struct TxTest {
    bool ok = false;
    int sent = 0, txDone = 0;
    const char* error = nullptr;
};
// Five short test packets at -18 dBm, then back to receiving. Blocks about
// half a second. Polls from a base station wait meanwhile.
TxTest txTest();
}  // namespace lora
