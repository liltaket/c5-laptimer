// The base station as a game controller for a flight simulator
// (common/sim_mode.h): the controller in the USB device, and the way of each
// stick packet from the receiver board's UART to the computer.
//
// The controller is a HID interface beside the serial port and the network
// adapter (usb_net.h), in the device only when that is stored: what a
// computer sees is settled before the core starts USB, so the linker wraps
// the core's call that starts it (platformio.ini).
//
// The way: the UART's interrupt stamps the frame's last byte and wakes a
// task that does nothing else; that one has TinyUSB's task give the newest
// report to the controller, at once or as soon as the computer has fetched
// the one before. The task has the modem's UART (Serial1) while on() is
// true, and only then: the others use it before and after.
#pragma once

#include "sim_mode.h"

namespace simUsb {

// Whether this start's USB device has the controller, and storing that for
// the next ones. False: it could not be stored.
bool controller();
bool keepController(bool keep);
// Whether this start goes on with the mode, and with whom.
sim::Start howStarted(sim::Choice* c);
// The mode is wanted from now on, over restarts too, or no longer.
void keep(const sim::Choice& c);
void forget();
void steady();   // it has been on for sim::kSteadyMs
// From setup(). False: the controller is wanted but there is no memory for it
// or its task, so the mode cannot be turned on. All it takes is taken then.
bool begin();

// The mode. pressedUs: when it was asked for (esp_timer_get_time()).
void start(const sim::Choice& c, const goggles::Uid& uid, uint32_t pressedUs);
bool on();
// The board is the modem again, with these settings sent to it. on() is
// false once that is done, a few ms later, and the controller is at rest.
void stop(const modem::Radio& radio);

// Follows this pilot from now on; the same one again starts the counts again.
void follow(const sim::Choice& c, const goggles::Uid& uid, uint32_t pressedUs);
void resetNumbers();
// The view's part of it, and the controller as it was then, until the next
// call. Only when controller().
const sim::Pad& look(sim::View* v);

// Restarts, and then into the mode.
[[noreturn]] void restartInto(const sim::Choice& c);

}  // namespace simUsb
