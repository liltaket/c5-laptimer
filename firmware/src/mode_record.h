// What the timer did with its time: awake, resting, on outside power or off,
// what changed it and how the battery was. One record for each change and a
// battery reading now and then, on flash as the laps are (lap_store.h), in an
// area of their own: they never take room from them.
//
//   kind      number               ms          value                    low    more
//   Mode      percent (127: not    when the    (mV - 2300) / 10, 0 not  Mode   Why |
//             known) | charging    mode began  known | (C + 100) << 8,         seat << 5
//             << 7                             0 there not known
//   Battery   the same             when        the same                 Mode   the savings
//                                                                              in use (plan::savings)
//
// A mode goes on until the next Mode record. When a start begins, the one
// before it ended without a word, unless it was turned off: Unknown says so,
// from the last moment known. Nobody can say how long that lasted but
// the dates of both starts. It is never taken for rest or awake.
//
// Shared with the base station, which has a copy. When they are written:
// mode_saver.h. No ESP-IDF in here: test/test_mode_saver.cpp.
#pragma once

#include <stdint.h>

#include "lap_store.h"

namespace modes {

enum class Mode : uint8_t { Unknown = 0, Awake = 1, Rest = 2, Cable = 3, Off = 4 };
// None: not known.
enum class Why : uint8_t {
    None = 0,
    // awake
    Start = 1, Signal = 2, Race = 3, Command = 4, Network = 5, Setting = 6, Unplugged = 7,
    Idle = 8,                              // rest
    Poe = 9, Usb = 10,                     // outside power
    Asked = 11, Flat = 12,                 // off
    Restart = 13, Crash = 14, PowerLost = 15,   // not known: how the start before ended
    Drone = 16,                            // awake: heard on a channel, whether a seat has it or not
};
constexpr uint8_t kLastMode = (uint8_t)Mode::Off, kLastWhy = (uint8_t)Why::Drone;

struct Battery {
    uint16_t mv = 0;   // 0: not known
    int pct = -1;      // -1: not known
    bool haveTemp = false;
    int tempC = 0;
    bool charging = false;
};

struct Now {
    Mode mode = Mode::Unknown;   // Unknown: not known at the moment; the one before stands
    Why why = Why::None;
    uint8_t seat = 0;            // of a Signal
    uint8_t savings = 0;         // in use (power_plan.h), in a Battery alone
    Battery battery;
};

laps::Record record(laps::Kind kind, uint16_t start, uint32_t ms, const Now& now);
Now nowOf(const laps::Record& r);

}  // namespace modes
