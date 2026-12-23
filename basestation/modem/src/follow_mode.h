// The board's other mode: from a sim::kFollow until the next modem::kConfig
// it follows the pilot's ExpressLRS handset, only listening, and sends each
// stick packet that passes to the base station at once (common/sim_frame.h).
//
// It cannot transmit: loop() in main.cpp runs none of the modem's code
// meanwhile, the radio's driver here (sx1280_rx.h) has no command for it, and
// the amplifier's transmit pin is low from before the radio's first command.
//
// The way into the bootloader works all the time, whatever the radio does:
// no wait is longer than the radio's start takes (25 ms), while the UART's
// interrupt keeps what comes in. Without that the board could only be
// flashed again by a button inside its case.
//
// The UID is in RAM only, and only until the mode ends.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "modem_frame.h"

namespace follow_mode {

// Once, right after Serial.begin().
void setup();
// A kFollow in the modem's mode. False: not one it can follow, and nothing
// has changed. True: the radio and the UART are this mode's, not the modem's.
bool start(const uint8_t* order, size_t n);
bool on();

struct Config {   // a kConfig's data, whether it is right or not
    uint8_t data[modem::kRadioBytes];
    size_t size;
};
// In place of the modem's loop() while on(). True when a kConfig has ended
// the mode: the radio is reset, the UART at modem::kBaud, and the kConfig,
// not answered yet, in *config.
bool loop(Config* config);

}  // namespace follow_mode
