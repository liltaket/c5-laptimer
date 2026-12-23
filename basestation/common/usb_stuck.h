// The ways an IN endpoint of the S3's USB controller (dwc2, slave mode) has
// been seen to stop sending: two told from its registers, and the network
// silent for a reason they did not show. No Arduino here:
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

// The network's frames, all counted since the start. The computer sends and
// gets no answer: seen once with a frame half in the FIFO, for good, while
// neither state above was there. A computer that sleeps or has the interface
// down sends nothing either.
class Silence {
public:
    // sent: went out; givenUp: found no room (usb_net.cpp); heard: from the
    // computer. True when it has to be restarted.
    bool check(uint32_t nowMs, uint32_t sent, uint32_t givenUp, uint32_t heard);

private:
    uint32_t sent_ = 0, givenUp_ = 0, heard_ = 0, sinceMs_ = 0;
};
constexpr uint32_t kSilentMs = 3000;     // a frame waits 20 ms for the one before it
constexpr uint32_t kSilentGivenUp = 4, kSilentHeard = 4;
constexpr uint32_t kSentBefore = 20;     // the computer has taken frames since this start

}  // namespace usbStuck
