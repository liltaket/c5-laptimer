// The race session as JSON and its format from a form, the same on the timer
// (webui.cpp) and on a base station (basestation/common/base_link.cpp): the
// `race` object of /api/state and POST /api/cmd cmd=format.
//
// race: {state: "idle" | "staged" | "running" | "finishing" | "waiting",
//        next: ms on the timer's clock when auto-start stages the next round, or null,
//        format: {end_by: "laps" | "mins", laps, mins, holeshot, auto (s, 0 off),
//                 delay_min, delay_max (s), min_lap_ms, rank: "laps" | "best" | "best3c" | "best3"},
//        rounds: [{n, final, end_by, laps, mins, holeshot, min_lap_ms,
//                  start, end_ms (null while it runs)}], the oldest first}
#pragma once

#include <stddef.h>

#include "race_logic.h"

namespace racejson {

// Each returns the length written, 0 if it did not fit (never cut short).
size_t state(racelogic::State s, uint32_t nextMs, char* out, size_t cap);   // "state":..,"next":..
size_t format(const racelogic::Format& f, char* out, size_t cap);           // {..}
size_t round(const racelogic::Round& r, char* out, size_t cap);             // {..}
constexpr size_t kPartCap = 256;   // always fits any of them

// cmd=format: end_by, laps, mins, holeshot (0/1), auto, delay_min, delay_max,
// min_lap_ms, rank; what is left out stays as in f. Null if f is now valid,
// else why not (a fixed text, safe in JSON).
const char* fromForm(const char* form, racelogic::Format& f);
// A form field, as the page sends it (no escapes): false if absent.
bool field(const char* form, const char* key, char* out, size_t cap);
bool intField(const char* form, const char* key, long* out);

}  // namespace racejson
