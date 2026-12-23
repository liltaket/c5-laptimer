// The base station as a game controller for a flight simulator
// (common/sim_mode.h): the USB device it is then, and the way of each stick
// packet from the receiver board's UART to the computer.
//
// In this mode a HID controller takes the serial port's place in the USB
// device; the network adapter (usb_net.h) and the page behind it stay. Which
// one this start is follows from the RAM the last restart left, before the
// core starts USB: the linker wraps the two calls of the core that say what
// the device consists of (platformio.ini).
//
// The way: the UART's interrupt stamps the frame's last byte and wakes a
// task that does nothing else; that one has TinyUSB's task give the newest
// report to the controller, at once or as soon as the computer has fetched
// the one before.
#pragma once

#include "sim_mode.h"

namespace simUsb {

// Whether this start is in simulator mode, and whom it was to follow.
bool on();
const sim::Choice& startedWith();

// In simulator mode, the rest from setup(). False: no memory.
bool begin(int rxPin, int txPin);
// Follows this pilot from now on; the same one again starts the counts again.
void follow(const sim::Choice& c, const goggles::Uid& uid);
void resetNumbers();

// The board's kInfo as it came. True when there is a new one.
bool boardSaid(char* out, size_t cap);
// The rest of the view, and a copy of the controller.
void look(sim::View* v, sim::Pad* pad);

// Restarts into the mode.
[[noreturn]] void restartInto(const sim::Choice& c);

}  // namespace simUsb
