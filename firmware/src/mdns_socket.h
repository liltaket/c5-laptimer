// The sockets for mdns.h, for the timer (netname.cpp) and the base station
// (basestation/station/src/local_name.cpp).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "lwip/sockets.h"

namespace mdns {

// A socket on the mDNS port that waits waitMs at most for a message. -1: none.
int openSocket(uint32_t waitMs);
// Hears the group on the interface with this address. Addresses are in
// network order. False if it could not.
bool join(int sock, uint32_t ip);
void ask(int sock, const char* name);   // whose it is
void announce(int sock, const char* name, uint32_t ip);
// Answers a message if it asks for name.
void reply(int sock, const uint8_t* msg, size_t size, const sockaddr_in& from, const char* name, uint32_t ip);

}  // namespace mdns
