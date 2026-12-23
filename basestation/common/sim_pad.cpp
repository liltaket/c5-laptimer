#include "sim_pad.h"

#include <new>

namespace sim {

// USB HID 1.11, 6.2.2, with the usages of the HID Usage Tables' Generic
// Desktop and Button pages. No report id: there is one report.
const uint8_t kReportDescriptor[] = {
    0x05, 0x01,                     // Usage Page (Generic Desktop)
    0x09, 0x04,                     // Usage (Joystick)
    0xA1, 0x01,                     // Collection (Application)
    0x15, 0x00,                     //   Logical Minimum (0)
    0x27, 0xFF, 0xFF, 0x00, 0x00,   //   Logical Maximum (65535)
    0x75, 0x10,                     //   Report Size (16)
    0x95, kAxes,                    //   Report Count (8)
    0x09, 0x30, 0x09, 0x31,         //   Usage (X), (Y)
    0x09, 0x32, 0x09, 0x33,         //   Usage (Z), (Rx)
    0x09, 0x34, 0x09, 0x35,         //   Usage (Ry), (Rz)
    0x09, 0x36, 0x09, 0x36,         //   Usage (Slider), (Slider)
    0x81, 0x02,                     //   Input (Data, Variable, Absolute)
    0x05, 0x09,                     //   Usage Page (Button)
    0x19, 0x01,                     //   Usage Minimum (1)
    0x29, kButtons,                 //   Usage Maximum (8)
    0x25, 0x01,                     //   Logical Maximum (1)
    0x75, 0x01,                     //   Report Size (1)
    0x95, kButtons,                 //   Report Count (8)
    0x81, 0x02,                     //   Input (Data, Variable, Absolute)
    0xC0,                           // End Collection
};
const size_t kReportDescriptorBytes = sizeof kReportDescriptor;

namespace {
constexpr uint32_t kLow = 172, kHigh = 1811, kMiddle = 992, kSwitchLow = 191;
}

Report reportOf(const uint16_t channels[elrs::kControls]) {
    Report r = {};
    for (unsigned i = 0; i < kAxes; ++i) {
        uint32_t c = channels[i] < kLow ? kLow : channels[i] > kHigh ? kHigh : channels[i];
        r.axis[i] = (uint16_t)(((c - kLow) * 65535 + (kHigh - kLow) / 2) / (kHigh - kLow));
    }
    for (unsigned i = 0; i < kButtons; ++i)
        if (channels[4 + i] > kMiddle) r.buttons |= (uint8_t)(1u << i);
    return r;
}

unsigned Delays::bucketOf(uint32_t us) {
    if (us < kSteps) return us;
    unsigned log = 31u - (unsigned)__builtin_clz(us);   // 3 and up
    unsigned b = kSteps * (log - 2) + (us >> (log - 3) & (kSteps - 1));
    return b < kBuckets ? b : kBuckets - 1;
}

void Delays::add(uint32_t us) {
    sum_ += us;
    ++count_;
    if (us > max_) max_ = us;
    ++buckets_[bucketOf(us)];
}

uint32_t Delays::percentile99() const {
    uint32_t above = count_ / 100;   // so many may be over it
    unsigned b = kBuckets - 1;
    for (; b; --b) {
        if (buckets_[b] > above) break;
        above -= buckets_[b];
    }
    if (b < kSteps) return b;
    if (b == kBuckets - 1) return max_;
    unsigned log = b / kSteps + 2;
    uint32_t top = ((kSteps + b % kSteps + 1) << (log - 3)) - 1;   // the bucket's highest
    return top < max_ ? top : max_;
}

Pad::Pad() { restChannels(); }

void Pad::restChannels() {
    for (unsigned i = 0; i < elrs::kControls; ++i)
        channels_[i] = i == kThrottle ? kLow : i < elrs::kSticks ? kMiddle : kSwitchLow;
}

void Pad::packet(const Sticks& s, uint32_t atUs, uint32_t wireUs) {
    elrs::readSticks(s.content, s.counter, s.switches, channels_);
    if (waits_ && sticks_) ++replaced_;
    newest_.atUs = atUs;
    newest_.beforeUs = s.heldUs + wireUs;
    resting_ = false;
    waits_ = sticks_ = true;
    ++packets_;
    times_.held.add(s.heldUs);
    times_.wire.add(wireUs);
}

void Pad::rest() {
    if (resting_) return;
    restChannels();
    resting_ = waits_ = true;
    sticks_ = false;
}

void Pad::tick(uint32_t nowUs) {
    if (!resting_ && nowUs - newest_.atUs >= kRestMs * 1000) rest();
}

bool Pad::take(Report* out, uint32_t nowUs) {
    if (!waits_) return false;
    *out = report();
    waits_ = false;
    out_ = sticks_;
    sticks_ = false;
    given_ = newest_;
    givenAtUs_ = nowUs;
    return true;
}

void Pad::refused() {
    waits_ = true;
    sticks_ = out_ && !resting_;   // it may have gone to rest meanwhile
    out_ = false;
}

bool Pad::fetched(uint32_t nowUs) {
    if (!out_) return false;
    out_ = false;
    times_.toUsb.add(givenAtUs_ - given_.atUs);
    times_.toComputer.add(nowUs - givenAtUs_);
    times_.total.add(given_.beforeUs + (nowUs - given_.atUs));
    return true;
}

// In place, both: a temporary of over 2 KB would be on the caller's stack.
void Pad::restart() { new (this) Pad; }

void Pad::resetTimes() {
    new (&times_) Times;
    packets_ = replaced_ = 0;
    out_ = false;   // the one on its way is no part of the new numbers
}

}  // namespace sim
