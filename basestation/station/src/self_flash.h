// The base station's own firmware: what it runs, and a new one uploaded
// from the page (POST /api/station/firmware), read by common/self_update.h
// into the other app slot as it comes in. A good upload restarts the base
// station into it; the new image is kept once it has run for a while
// (kKeepMs) and its modem has answered, and the bootloader goes back to the
// old one if it restarts before that.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace selfFlash {

void begin();
// Keeps a new image that has run long enough, with the modem's radio set up
// by it, and restarts after a good upload.
void loop(uint32_t nowMs, bool modemReady);

// The upload, as the web server hands it over.
void uploadStart();
void uploadWrite(const uint8_t* p, size_t n);
void uploadEnd(uint32_t nowMs);
void uploadAborted();
// After uploadEnd: why it was refused, or null (the base station restarts in a moment).
const char* uploadError();
// A new image is written and the restart into it is due.
bool restarting();

// {"version":"...","id":"<ELF id>","on_trial":false}
void describe(char* out, size_t cap);

}  // namespace selfFlash
