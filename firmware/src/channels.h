// The 5.8 GHz video channels, LapRF's six bands of eight (laprf_usb.cpp,
// channel_finder.h; the page has the same table). No ESP-IDF here.
#pragma once

#include <stdint.h>

namespace channels {

constexpr unsigned kBandCount = 6, kPerBand = 8, kCount = kBandCount * kPerBand;
constexpr unsigned kRaceband = 1;   // its place in kMhz
// LapRF's order: F, R, E, B, A, L.
constexpr uint16_t kMhz[kBandCount][kPerBand] = {
    {5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880},
    {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917},
    {5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945},
    {5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866},
    {5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725},
    {5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621},
};
constexpr uint16_t kMinMhz = 5180, kMaxMhz = 5917;   // what the receiver takes (scan_core.h)

}  // namespace channels
