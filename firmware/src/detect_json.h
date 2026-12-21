// The pass finder as JSON, and its changes from a form, the same wherever the
// page's API is served (webui.cpp on the timer; a base station can use it
// too): the `detect` object of GET /api/state and POST /api/cmd cmd=detect
// and cmd=calibrate. No ESP-IDF here.
//
// detect: {linked, auto, adapt, sens, drop (the shared set),
//          seats: [{own, auto, adapt, sens, drop (its own set, in force while own),
//                   enter, exit, floor, peak (wire units, null while not known),
//                   cal: "idle" | "floor" | "fly" | "done" | "failed",
//                   cal_at (ms on the timer's clock, null if not since the start),
//                   cal_err: "signal" | "timeout" | null}]}
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "detect.h"

namespace detectjson {

// Each returns the length written, 0 if it did not fit (never cut short).
// "linked":..,"auto":..,"adapt":..,"sens":..,"drop":..
size_t settings(bool linked, const detect::Settings& s, char* out, size_t cap);
size_t seat(const detect::SeatView& v, char* out, size_t cap);   // {..}
constexpr size_t kPartCap = 256;   // always fits either

// cmd=detect[&seat=0-7][&linked=0|1][&own=0|1][&auto=0|1][&adapt=0|1][&sens=]
// [&drop=][&peak=]: without seat the shared set, with it the seat's own; own
// and peak only with a seat. What is left out stays. own=1 starts the seat's
// set as a copy of the shared one and unlinks; linked=1 ends every seat's
// own set; peak sets a known peak (a pilot's), 0 forgets it. Null if *out is
// a change to apply, else why not (a fixed text, safe in JSON).
const char* changeFromForm(const char* form, detect::Change* out);
// cmd=calibrate&seat=0-7|all&step=floor|fly|cancel; seatsOn: bit per seat that
// is on (floor and fly only on those).
const char* calibrationFromForm(const char* form, uint8_t seatsOn, detect::Change* out);

}  // namespace detectjson
