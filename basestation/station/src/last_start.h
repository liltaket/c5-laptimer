// Why the base station last started, and where it crashed if it has: what
// is left to go by after a fault nobody watched. The reason is the chip's;
// the crash comes from the dump ESP-IDF's panic handler writes to the
// coredump partition, which stays, also without power, until the next one.
// A restart by the interrupt watchdog has been seen to leave no dump, so the
// panic handler's own findings are kept as well, before the dump is tried.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace lastStart {

// Reads the dump, and moves what the panic handler kept to flash. Once, at
// the start.
void begin();
// {"reason":"power on","up_s":n,"heap_low":the least memory free since,
//  "unused_called":"" or the functions of unused_parts.h called since,
//  "crash":null | {"task","pc","cause","trace":[...],"id":the start of the
//  ELF id of the image that crashed, which may be an earlier one},
//  "fault":null | the last panic or watchdog of any image: {"why" as reason,
//  "handled":false if the chip restarted before the panic handler ran,
//  "cause" in ESP-IDF's panic_reason.h, "cores":[{"task","trace":[...]},...],
//  "usb":[usbGuard::Registers],"id"}}.
// firmware.elf of that image and addr2line give the lines.
size_t describe(uint32_t nowMs, char* out, size_t cap);
constexpr size_t kDescribe = 1300;

}  // namespace lastStart
