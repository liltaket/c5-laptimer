// The two ways an IN endpoint of the S3's USB controller (dwc2, slave mode)
// has been seen to stop sending, told from its registers. No Arduino here:
// test/test_usb_stuck.cpp. station/src/usb_guard.cpp reads the registers
// and repairs what this finds.
#pragma once

#include <stdint.h>

namespace usbStuck {

struct InEndpoint {
    uint32_t ctl;        // DIEPCTLn
    uint32_t tsiz;       // DIEPTSIZn
    uint32_t fifoFree;   // DTXFSTSn: words free in its TX FIFO
    uint32_t fifoDepth;  // words in its TX FIFO
    bool refillOn;       // its bit in DIEPEMPMSK
};

enum class State : uint8_t {
    Ok,
    // Bytes still to write and no FIFO-empty interrupt to write them: the
    // driver never leaves a transfer so, when read under its lock.
    NoRefill,
    // Every byte written, packets still to send and the FIFO empty: the
    // packets are gone and the transfer never completes.
    Lost,
};

State classify(const InEndpoint& e);

// One endpoint from check to check. Lost only once the same registers are
// read twice: a packet leaves the FIFO a moment before its count drops.
class Watch {
public:
    State check(const InEndpoint& e);

private:
    uint32_t lostTsiz_ = 0;
};

}  // namespace usbStuck
