// The race session as JSON and its format from a form, the same on the timer
// (webui.cpp) and on a base station (basestation/common/base_link.cpp): the
// `race` object of /api/state and POST /api/cmd cmd=format.
//
// race: {session: a number, new when the rounds are forgotten (cmd=session),
//        state: "idle" | "staged" | "running" | "finishing" | "waiting",
//        next: ms on the timer's clock when auto-start stages the next round, or null,
//        format: {end_by: "laps" | "mins", laps, mins, holeshot, auto (s, 0 off),
//                 delay_min, delay_max (s), min_lap_ms, rank: "laps" | "best" | "best3c" | "best3"},
//        rounds: [{n, final, end_by, laps, mins, holeshot, min_lap_ms,
//                  start, end_ms (null while it runs)}], the oldest first}
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "race_logic.h"

namespace racejson {

// Each returns the length written, 0 if it did not fit (never cut short).
// "session":..,"state":..,"next":..
size_t state(uint8_t session, racelogic::State s, uint32_t nextMs, char* out, size_t cap);
size_t format(const racelogic::Format& f, char* out, size_t cap);           // {..}
size_t round(const racelogic::Round& r, char* out, size_t cap);             // {..}
constexpr size_t kPartCap = 256;   // always fits any of them

// cmd=format: end_by, laps, mins, holeshot (0/1), auto, delay_min, delay_max,
// min_lap_ms, rank; what is left out stays as in f. Null if f is now valid,
// else why not (a fixed text, safe in JSON).
const char* fromForm(const char* form, racelogic::Format& f);

// cmd=start's by: the last moment the start may be carried out, in ms on the
// timer's clock (timer.now, which wraps at 2^32); one held up on its way does
// not begin a round nobody expects. nowMs is that clock now. Null if there is
// time left (in leftMs, kNoLimit without a by), else why not. A by further
// ahead than kStartAheadMs is refused too: it is from before a restart.
constexpr uint32_t kStartAheadMs = 30000;
constexpr const char* kTooLate = "the start came too late";
constexpr const char* kOtherClock = "the start's time does not fit the timer's clock: press Start again";
constexpr uint32_t kNoLimit = UINT32_MAX;
const char* startBy(const char* form, uint32_t nowMs, uint32_t* leftMs);

// cmd=stop's start: the start of the round it is for, as in rounds, so that
// one held up on its way does not stop the next round. False if left out or
// unreadable: then it stops whatever runs.
bool stopStart(const char* form, uint32_t* startMs);
constexpr const char* kAnotherRound = "another round has started since";

}  // namespace racejson
