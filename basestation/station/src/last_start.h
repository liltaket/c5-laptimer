// Why the base station last started, and where it crashed if it has: what
// is left to go by after a fault nobody watched. The reason is the chip's;
// the crash comes from the dump ESP-IDF's panic handler writes to the
// coredump partition, which stays, also without power, until the next one.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace lastStart {

// Reads the dump. Once, at the start.
void begin();
// {"reason":"power on","up_s":n,"heap_low":the least memory free since,
//  "unused_called":"" or the functions of unused_parts.h called since,
//  "crash":null | {"task","pc","cause","trace":[...],"id":the start of the
//  ELF id of the image that crashed, which may be an earlier one}}.
// firmware.elf of that image and addr2line give the lines.
size_t describe(uint32_t nowMs, char* out, size_t cap);
constexpr size_t kDescribe = 600;

}  // namespace lastStart
