// The pass finder as JSON, and its changes from a form, the same wherever the
// page's API is served (webui.cpp on the timer; a base station can use it
// too): the `detect` object of GET /api/state and POST /api/cmd cmd=detect
// and cmd=calibrate. No ESP-IDF here.
//
// detect: {mode: "manual" | "auto" | "tuned", linked, adapt, sens (the shared
//          set, for Tuned), drop (Manual's pass end),
//          seats: [{state: "ok" | "learning" | "unsure" | null (no readings),
//                   held (rises held back that can still be passes, 0-6),
//                   own, adapt, sens (its own set, in force while own),
//                   enter (Manual: the start of a pass, else the lowest top
//                   that counts), exit (Manual only), floor, peak (the
//                   passes' usual top); wire units, null while not known,
//                   cal: "idle" | "fly" (waits for a fly-through) | "done" |
//                   "failed" (none came),
//                   cal_at (ms on the timer's clock, null if not since the start)}]}
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "detect.h"

namespace detectjson {

// Each returns the length written, 0 if it did not fit (never cut short).
// "mode":..,"linked":..,"adapt":..,"sens":..,"drop":..
size_t settings(const detect::Common& c, char* out, size_t cap);
size_t seat(const detect::SeatView& v, char* out, size_t cap);   // {..}
constexpr size_t kPartCap = 256;   // always fits either

// cmd=detect[&mode=manual|auto|tuned][&seat=0-7][&linked=0|1][&own=0|1]
// [&adapt=0|1][&sens=][&drop=][&peak=]: mode and drop are for all seats.
// adapt and sens without a seat are the shared set, with it the seat's own;
// own and peak only with a seat. What is left out stays. own=1 starts the
// seat's set as a copy of the shared one and unlinks; linked=1 ends every
// seat's own set; peak sets the usual top (a pilot's), 0 forgets it. Null if
// *out is a change to apply, else why not (a fixed text, safe in JSON).
const char* changeFromForm(const char* form, detect::Change* out);
// cmd=calibrate&seat=0-7|all&step=fly|cancel; seatsOn: bit per seat that is on
// (fly only on those, and only in mode tuned).
const char* calibrationFromForm(const char* form, detect::Mode mode, uint8_t seatsOn, detect::Change* out);

}  // namespace detectjson
