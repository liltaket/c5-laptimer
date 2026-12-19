// The SX1281 2.4 GHz LoRa radio on the shared SPI bus (lora.cpp). It
// receives all the time; the only transmitting is the test asked for with
// POST /api/hw/test {"what":"lora_tx"}. Driver and transmit limits:
// sx1281.h; packet header: lora_packet.h.
#pragma once

#include <stdint.h>

#include "hw_json.h"

#ifndef C5LT_LORA_TX
#define C5LT_LORA_TX 1   // 0: a build that can never transmit
#endif

namespace lora {
constexpr int kFreqMhz = 2440;
void begin();               // after c5lt::spiBus(); the chip starts in poll()
void poll(int64_t nowUs);   // periph task
void snapshot(hw::Lora& out);

struct TxTest {
    bool ok = false;
    int sent = 0, txDone = 0;
    const char* error = nullptr;
};
// Five short test packets at -18 dBm, then back to receiving. Blocks about
// half a second.
TxTest txTest();
}  // namespace lora
