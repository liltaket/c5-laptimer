#include "lap_json.h"

#include <stdarg.h>
#include <stdio.h>

#include "laprf_usb.h"
#include "wall_time.h"

namespace lapjson {
namespace {

size_t print(char* out, size_t cap, const char* format, ...) __attribute__((format(printf, 3, 4)));
size_t print(char* out, size_t cap, const char* format, ...) {
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(out, cap, format, args);
    va_end(args);
    if (n >= 0 && (size_t)n < cap) return (size_t)n;
    if (cap) *out = 0;
    return 0;
}

const char* yes(bool b) { return b ? "true" : "false"; }

}  // namespace

size_t saved(const laps::Saved& s, char* out, size_t cap) {
    return print(out, cap, "{\"works\":%s,\"laps\":%u,\"all\":%s,\"waiting\":%u,\"lost\":%lu,\"full\":%s,\"clearing\":%s,\"failures\":%lu,"
                 "\"area\":%u,\"newest\":%lu}",
                 yes(s.works), s.passes, yes(s.works && !s.waiting && !s.lost), s.waiting, (unsigned long)s.lost, yes(s.full), yes(s.clearing), (unsigned long)s.failures,
                 s.area, (unsigned long)s.newest);
}

size_t record(laps::Place at, const laps::Record& r, char* out, size_t cap) {
    const unsigned long place = at, ms = r.ms;
    switch (r.kind) {
        case laps::Kind::Pass:
            return print(out, cap, "{\"at\":%lu,\"boot\":%u,\"n\":%u,\"seat\":%u,\"ms\":%lu,\"peak\":%u,\"mhz\":%u%s}", place, r.start, r.number,
                         r.low, ms, laprf::levelOf(laps::peakOf(r)), laps::mhzOf(r),
                         laps::peakOf(r) & laprf::kDoubt ? ",\"doubt\":1" : "");
        case laps::Kind::RoundStart: {
            const racelogic::Round round = laps::roundOf(r);
            return print(out, cap,
                         "{\"at\":%lu,\"boot\":%u,\"round\":%u,\"start\":%lu,\"final\":%s,\"end_by\":\"%s\",\"laps\":%u,\"mins\":%u,"
                         "\"holeshot\":%s,\"min_lap_ms\":%u}",
                         place, r.start, round.n, ms, yes(round.final), round.endBy == racelogic::EndBy::Time ? "mins" : "laps",
                         round.laps, round.mins, yes(round.holeshot), round.minLapDs * 100u);
        }
        case laps::Kind::RoundEnd:
            return print(out, cap, "{\"at\":%lu,\"boot\":%u,\"round\":%u,\"end\":%lu}", place, r.start, r.number, ms);
        case laps::Kind::Date:
            return print(out, cap, "{\"at\":%lu,\"boot\":%u,\"utc\":%lld,\"ms\":%lu,\"from\":%s}", place, r.start,
                         (long long)laps::utcOf(r), ms, walltime::fromJson((walltime::From)r.more));
        case laps::Kind::LoanStart:
        case laps::Kind::LoanEnd:
            return print(out, cap, "{\"at\":%lu,\"boot\":%u,\"lent\":%s,\"ms\":%lu}", place, r.start, yes(r.kind == laps::Kind::LoanStart), ms);
        case laps::Kind::Cleared:
            return print(out, cap, "{\"at\":%lu,\"boot\":%u,\"cleared\":%lu}", place, r.start, ms);
        default:
            return print(out, cap, "{\"at\":%lu}", place);
    }
}

}  // namespace lapjson
