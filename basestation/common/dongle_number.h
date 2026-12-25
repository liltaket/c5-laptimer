// The base station's number, for more than one of them in one computer (GET
// and POST /api/address), without Arduino. All have the same address
// otherwise, and the computer then reaches only one of them.
//
// Number 1, which each has until another is chosen, is 192.168.7.1 and
// laptimer.local. Number 2 is 192.168.72.1 and laptimer-2.local, and so on
// to 9: not 192.168.8.1, which many routers have for themselves. The
// number is stored and read before USB starts (station/src/own_number.cpp),
// so a new one takes a restart.
//
//   GET  /api/address   ../README.md has the answer
//   POST /api/address   number=1 to 9
//
// test/test_dongle_number.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace nr {

constexpr uint8_t kNumbers = 9;

// What was stored, or 1 if it cannot be a number: the page is never lost.
constexpr uint8_t numberFrom(uint32_t stored) { return stored >= 1 && stored <= kNumbers ? (uint8_t)stored : 1; }
// The third byte of its address: 192.168.<net>.1.
constexpr uint8_t net(uint8_t number) { return number == 1 ? 7 : (uint8_t)(70 + number); }

struct Names {
    char address[16];   // "192.168.72.1"
    char host[12];      // "laptimer-2", without .local
    char usb[32];       // "Lap timer - laptimer-2.local"
};
Names names(uint8_t number);

// A POST's number, 0 if there is none that can be.
uint8_t readNumber(const char* form);
// The answers, their length or 0 if they do not fit. refused: why the last
// restart for a new number did not come, or null.
size_t describe(uint8_t number, bool restarting, const char* refused, char* out, size_t cap);
size_t accepted(uint8_t number, bool restarting, char* out, size_t cap);

}  // namespace nr
