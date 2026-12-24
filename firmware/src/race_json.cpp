#include "race_json.h"

#include "form.h"

#include <stdio.h>
#include <string.h>

namespace racejson {
namespace {

using racelogic::EndBy;
using racelogic::Rank;

// A time on the timer's clock. Not form::integer: a long has 31 bits on the
// timer, its clock 32.
bool clockTime(const char* text, uint32_t* out) {
    size_t n = strlen(text);
    if (!n || n > 10 || strspn(text, "0123456789") != n) return false;
    uint64_t v = 0;
    for (size_t i = 0; i < n; ++i) v = v * 10 + (uint64_t)(text[i] - '0');
    *out = (uint32_t)v;
    return v <= UINT32_MAX;
}

size_t done(int n, size_t cap) { return n < 0 || (size_t)n >= cap ? 0 : (size_t)n; }

const char* endName(EndBy e) { return e == EndBy::Time ? "mins" : "laps"; }

const char* const kRanks[] = {"laps", "best", "best3c", "best3"};
const char* const kStates[] = {"idle", "staged", "running", "finishing", "waiting"};

}  // namespace

size_t state(uint8_t session, racelogic::State s, uint32_t nextMs, char* out, size_t cap) {
    unsigned i = (unsigned)s;
    const char* name = i < sizeof kStates / sizeof *kStates ? kStates[i] : "idle";
    char next[16] = "null";
    if (nextMs) snprintf(next, sizeof next, "%lu", (unsigned long)nextMs);
    return done(snprintf(out, cap, "\"session\":%u,\"state\":\"%s\",\"next\":%s", session, name, next), cap);
}

size_t format(const racelogic::Format& f, char* out, size_t cap) {
    unsigned r = (unsigned)f.rank;
    return done(snprintf(out, cap,
                         "{\"end_by\":\"%s\",\"laps\":%u,\"mins\":%u,\"holeshot\":%s,\"auto\":%u,\"delay_min\":%u,"
                         "\"delay_max\":%u,\"min_lap_ms\":%u,\"rank\":\"%s\"}",
                         endName(f.endBy), f.laps, f.mins, f.holeshot ? "true" : "false", f.autoS, f.delayMinS,
                         f.delayMaxS, f.minLapDs * 100u, r < 4 ? kRanks[r] : "laps"),
                cap);
}

size_t round(const racelogic::Round& r, char* out, size_t cap) {
    char end[16] = "null";
    if (r.endMs) snprintf(end, sizeof end, "%lu", (unsigned long)r.endMs);
    return done(snprintf(out, cap,
                         "{\"n\":%u,\"final\":%s,\"end_by\":\"%s\",\"laps\":%u,\"mins\":%u,\"holeshot\":%s,"
                         "\"min_lap_ms\":%u,\"start\":%lu,\"end_ms\":%s}",
                         r.n, r.final ? "true" : "false", endName(r.endBy), r.laps, r.mins,
                         r.holeshot ? "true" : "false", r.minLapDs * 100u, (unsigned long)r.startMs, end),
                cap);
}

const char* fromForm(const char* form, racelogic::Format& f) {
    racelogic::Format n = f;
    char text[12];
    long v;
    const char* range = "out of range: laps 1-50, mins 1-30, auto 0 or 10-900 s, delays 0-30 s (min <= max), "
                        "min_lap_ms 0-60000";
    if (form::has(form, "end_by")) {
        if (!form::text(form, "end_by", text, sizeof text)) text[0] = 0;
        if (!strcmp(text, "laps")) n.endBy = EndBy::Laps;
        else if (!strcmp(text, "mins")) n.endBy = EndBy::Time;
        else return "end_by must be laps or mins";
    }
    if (form::has(form, "rank")) {
        if (!form::text(form, "rank", text, sizeof text)) text[0] = 0;
        unsigned i = 0;
        while (i < 4 && strcmp(text, kRanks[i])) ++i;
        if (i == 4) return "rank must be laps, best, best3c or best3";
        n.rank = (Rank)i;
    }
    auto num = [&](const char* key, long lo, long hi, long* out) {
        if (!form::has(form, key)) return true;   // left out
        if (!form::integer(form, key, &v) || v < lo || v > hi) return false;
        *out = v;
        return true;
    };
    long laps = n.laps, mins = n.mins, hs = n.holeshot, au = n.autoS, dmin = n.delayMinS, dmax = n.delayMaxS,
         minLap = n.minLapDs * 100L;
    if (!num("laps", 1, 50, &laps) || !num("mins", 1, 30, &mins) || !num("holeshot", 0, 1, &hs) ||
        !num("auto", 0, 900, &au) || !num("delay_min", 0, 30, &dmin) || !num("delay_max", 0, 30, &dmax) ||
        !num("min_lap_ms", 0, 60000, &minLap))
        return range;
    n.laps = (uint8_t)laps;
    n.mins = (uint8_t)mins;
    n.holeshot = hs != 0;
    n.autoS = (uint16_t)au;
    n.delayMinS = (uint8_t)dmin;
    n.delayMaxS = (uint8_t)dmax;
    n.minLapDs = (uint16_t)((minLap + 50) / 100);
    if (!racelogic::valid(n)) return range;
    f = n;
    return nullptr;
}

const char* startBy(const char* form, uint32_t nowMs, uint32_t* leftMs) {
    *leftMs = kNoLimit;
    if (!form::has(form, "by")) return nullptr;
    char given[16];
    uint32_t by;
    if (!form::text(form, "by", given, sizeof given) || !clockTime(given, &by)) return "by must be a time on the timer's clock";
    int32_t left = (int32_t)(by - nowMs);
    if (left < 0) return kTooLate;
    if ((uint32_t)left > kStartAheadMs) return kOtherClock;
    *leftMs = (uint32_t)left;
    return nullptr;
}

bool stopStart(const char* form, uint32_t* startMs) {
    char given[16];
    return form::text(form, "start", given, sizeof given) && clockTime(given, startMs);
}

}  // namespace racejson
