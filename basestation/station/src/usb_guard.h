// Keeps the USB device (serial port and network adapter) sending under load.
// TinyUSB's driver for the S3's controller (dwc2, slave mode, prebuilt in
// the Arduino core) stalls its IN endpoints in three ways; usb_guard.cpp
// takes them in turn:
//
// - Its interrupt and dcd_edpt_xfer() both fill the TX FIFOs and the
//   FIFO-empty interrupt mask, and only dcd_edpt_xfer() takes its lock, so
//   they meet when they run on different cores. Both now take one more lock
//   (the linker wraps them, see platformio.ini).
// - It lays the TX FIFOs out from the top of 256 words, but the controller
//   reports 200 (GHWCFG3), and it gives the serial port's notification
//   endpoint (IN 5) FIFO 5, which the S3 does not have: its size register
//   is FIFO 1's. The FIFOs are laid out again once the endpoints open.
//   With the simulator's controller (sim_usb.h) there is one endpoint more
//   than it takes, so the notification endpoint, which never sends
//   anything, is opened here without it.
// - Even so an endpoint is still seen stuck now and then (common/usb_stuck.h):
//   poll() turns a missing interrupt back on, and restarts the base station
//   when packets were lost or the computer stopped seeing it. The restarts
//   are counted across them and shown in /api/station.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace usbGuard {

// From loop().
void poll(uint32_t nowMs);
// The repairs as a JSON object, for /api/station.
size_t describe(char* out, size_t cap);

// The controller at a fault (last_start.h), in the order it is shown.
struct Registers {
    uint32_t inside;   // 1: TinyUSB's interrupt was running, which has waits without an end
    uint32_t gintsts, gintmsk, daint, grstctl, dsts, diepempmsk;
    uint32_t in0Ctl, in0Int, in0Tsiz, out0Ctl, out0Int;
};
void read(Registers* r);   // from the panic handler
// Whether the last restart cut TinyUSB's interrupt off.
uint32_t insideAtRestart();

}  // namespace usbGuard
