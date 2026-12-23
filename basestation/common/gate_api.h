// The API calls about the timer: its link (/api/state, /api/cmd, /api/time),
// its update (/api/ota) and whose it is (/api/pair), and which of them wait
// for each other. From Wi-Fi or USB alike, but whose it is only USB may
// change. No Arduino here: test/test_ota_link.cpp.
#pragma once

#include "ota_update.h"
#include "pairs.h"

namespace base {

struct Gate {
    Link& link;
    Updater& updater;
    Pairs& pairs;
    // usb: the request came over the cable. trial: this base station's own
    // new firmware may still go back, or it restarts into one: an older one
    // knows nothing of a pair, and could not reach the timer.
    int api(const char* method, const char* path, const char* form, bool usb, bool trial, uint32_t nowMs, char* out, size_t cap, size_t* len);
};

}  // namespace base
