// A USB network adapter (CDC-NCM) beside the USB serial port: a computer
// that plugs in gets a private network to the base station, which is
// 192.168.7.1 and serves the same page and API there. Its DHCP server hands
// out 192.168.7.2 to .101 with no router and no DNS server, so the computer
// keeps its own internet connection.
//
// The USB descriptor is registered before setup() (the core starts USB
// before it); begin() brings up the network interface.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace usbNet {

// After Network.begin(). False if the interface could not be set up.
bool begin();
// Whether an address (network order) is of this network. A request came from
// it if both its ends are: an answer to somebody elsewhere who claims an
// address here goes out over USB, so they get no connection.
bool on(uint32_t ip);
// Frames that went out, that were given up, and from the computer.
struct Frames {
    uint32_t sent, givenUp, heard;
};
Frames frames();
// The adapter's frame counts as a JSON object, for /api/station.
size_t describe(char* out, size_t cap);

}  // namespace usbNet
