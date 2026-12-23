// The game controller a computer sees while the pilot flies a simulator,
// and how long each stick packet takes to get there. The USB side is
// station/src/sim_usb.cpp. No Arduino here: test/test_sim.cpp.
//
// The newest packet always wins: one report at most waits for the computer
// to fetch the one before, and a packet that comes meanwhile replaces it.
// The sticks never stay where they were: when none has come for kRestMs, or
// the mode is turned off, the controller goes to rest.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "sim_frame.h"

namespace sim {

// Eight axes, channels 1 to 8 in that order as X Y Z Rx Ry Rz Slider Slider,
// 172 to 1811 channel units spread over 0 to 65535, and eight buttons,
// channels 5 to 12, pressed above the middle. So the sticks are the first
// four axes, and the arm switch the first button.
constexpr unsigned kAxes = 8, kButtons = 8;
struct __attribute__((packed)) Report {
    uint16_t axis[kAxes];   // little-endian on both chips, as HID has it
    uint8_t buttons;
};
extern const uint8_t kReportDescriptor[];
extern const size_t kReportDescriptorBytes;
// The rest: the sticks in the middle, the throttle (channel 3, as handsets
// have it) at its bottom, and every switch off.
constexpr unsigned kThrottle = 2;
constexpr uint32_t kRestMs = 100;
Report reportOf(const uint16_t channels[elrs::kControls]);

// Times of one stage: how many, their mean and largest, and the 99th
// percentile to an eighth (steps of a power of two in eight parts).
class Delays {
public:
    void add(uint32_t us);
    uint32_t count() const { return count_; }
    uint32_t mean() const { return count_ ? (uint32_t)((sum_ + count_ / 2) / count_) : 0; }
    uint32_t largest() const { return max_; }
    // Not under the real one, and an eighth over it at most.
    uint32_t percentile99() const;

private:
    static constexpr unsigned kSteps = 8, kBuckets = kSteps * 14;   // the last from 61440 us on
    static unsigned bucketOf(uint32_t us);
    uint64_t sum_ = 0;
    uint32_t count_ = 0, max_ = 0;
    uint32_t buckets_[kBuckets] = {};
};

// A packet's way, stage by stage. toComputer ends when the USB controller
// says that the computer has fetched the report; what the computer does with
// it after that nobody here can see. toUsb and later are of the packets that
// were not replaced by a newer one while they waited.
struct Times {
    Delays held;         // the packet's end to the frame's first byte, on the receiver board
    Delays wire;         // the frame on the UART: worked out from its length, not measured
    Delays toUsb;        // the frame's last byte here to its report given to USB
    Delays toComputer;   // given to fetched
    Delays total;
};

class Pad {
public:
    Pad();
    // A stick packet, whose frame's last byte came at atUs and which was on
    // the UART for wireUs.
    void packet(const Sticks& s, uint32_t atUs, uint32_t wireUs);
    // To rest: at once, and when the last packet is kRestMs old.
    void rest();
    void tick(uint32_t nowUs);
    // The report once more, for a computer that has just come.
    void again() { waits_ = true; }
    // The newest report if the computer has not had it. For the one place
    // that gives reports to USB; fetched() once the computer has it, or
    // refused() if USB did not take it.
    bool take(Report* out, uint32_t nowUs);
    void refused();
    bool fetched(uint32_t nowUs);   // true if it was a packet's

    const uint16_t* channels() const { return channels_; }
    Report report() const { return reportOf(channels_); }
    bool resting() const { return resting_; }
    const Times& times() const { return times_; }
    uint32_t packets() const { return packets_; }
    uint32_t replaced() const { return replaced_; }
    void resetTimes();
    void restart();   // all as new, for another pilot

private:
    void restChannels();
    struct Way {
        uint32_t atUs = 0, beforeUs = 0;   // at the last byte here, and the time until then
    };
    uint16_t channels_[elrs::kControls];
    Way newest_, given_;
    uint32_t givenAtUs_ = 0;
    bool resting_ = true;
    bool waits_ = true;    // the computer has not had the newest report: at first the rest
    bool sticks_ = false;  // which is a packet's
    bool out_ = false;     // a packet's was given to USB and is not fetched yet
    uint32_t packets_ = 0, replaced_ = 0;
    Times times_;
};

}  // namespace sim
