// Why the base station last started, and where it crashed if it has: what
// is left to go by after a fault nobody watched. The reason is the chip's;
// the crash comes from the dump ESP-IDF's panic handler writes to the
// coredump partition, which stays, also without power, until the next one.
// A restart by the interrupt watchdog has been seen to leave no dump, so the
// panic handler's own findings are kept as well, before the dump is tried.
// Nor does that handler run when a core hangs on a bus: so each core also
// watches the other's ticks, and keeps where it stopped.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace lastStart {

// Reads the dump, and moves what the panic handler kept to flash. Once, at
// the start.
void begin();
// Notes when the least memory free got lower. Once a second, from loop().
void watchMemory(uint32_t nowMs);
// {"reason":"power on","up_s":n,"heap_free":the memory free now,"heap_low":the
//  least since the start,"heap_low_at_s":when after the start it got there,
//  "unused_called":"" or the functions of unused_parts.h called since,
//  "crash":null | {"task","pc","cause","trace":[...],"id":the start of the
//  ELF id of the image that crashed, which may be an earlier one},
//  "fault":null | the last panic or watchdog of any image: {"why" as reason,
//  "handled":false if the chip restarted before the panic handler ran,
//  "cause" in ESP-IDF's panic_reason.h, "cores":[{"task","trace":[...]},...],
//  "usb":[usbGuard::Registers],
//  "stuck":{"core":which stopped, seen by the other, or -1,"ticks":[of each],
//  "last":[instruction and return address at core 0's last tick, core 1's],
//  "at":["pc sp state address data" of it, 60, 61 and 200 ms after],
//  "longest_ms"},"id"}}. "tick_gap_ms": the longest since the start.
// firmware.elf of that image and addr2line give the lines.
size_t describe(uint32_t nowMs, char* out, size_t cap);

}  // namespace lastStart
