// The base station's own firmware: what it runs, and a new one uploaded
// from the page (POST /api/station/firmware), read by common/self_update.h
// into the other app slot as it comes in. A good upload restarts the base
// station into it; the new image is kept once it has run for a while
// (kKeepMs) and its modem has answered, and the bootloader goes back to the
// old one if it restarts before that (but tryAgain()). An image that comes in next to the
// timer's update is written and checked, but not started: common/self_turn.h.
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
// True if the image is written whole and checked. The bootloader is told of
// it by start() only; drop() leaves it.
bool uploadEnd();
void uploadAborted(const char* why);
void start(uint32_t nowMs);   // it restarts into it in a moment
void drop(const char* why);
// Why the last image was refused or dropped, or null.
const char* uploadError();
// A new image is written and the restart into it is due.
bool restarting();
// This image is on trial: unless it is kept, the one before runs again, also
// after any restart now.
bool mayGoBack();
// Before a restart that says nothing about this image, as one for USB: on
// trial it gets one more. Only once, an image that always needs it goes back.
void tryAgain();

// {"version":"...","id":"<ELF id>","on_trial":false,"protocol":n,
//  "beside":true (it takes its own image next to the timer's update),
//  "waits":an image is written and waits for the timer, "refused":uploadError()}
void describe(bool waits, char* out, size_t cap);

}  // namespace selfFlash
