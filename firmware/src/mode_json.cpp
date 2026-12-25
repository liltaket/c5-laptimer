#include "mode_json.h"

#include <stdio.h>
#include <string.h>

#include <memory>
#include <new>

#include "power_plan.h"
#include "wall_time.h"

namespace modejson {
namespace {

using laps::Kind;
using laps::Place;
using laps::Placed;
using laps::Record;

constexpr unsigned kRead = 48;   // at once: an answer's items, and the dates among them

const char* const kModes[] = {"unknown", "awake", "rest", "cable", "off"};
static_assert(sizeof kModes / sizeof *kModes == modes::kLastMode + 1);
const char* const kWhys[] = {nullptr, "start", "signal", "race", "command", "network", "setting", "unplugged",
                             "idle", "poe", "usb", "asked", "flat", "restart", "crash", "power_lost",
                             "drone"};
static_assert(sizeof kWhys / sizeof *kWhys == modes::kLastWhy + 1);

struct Text {
    char s[24];
};
Text number(bool known, long long v) {
    Text t = {"null"};
    if (known) snprintf(t.s, sizeof t.s, "%lld", v);
    return t;
}

// The date of each start among some records: the last one saved counts.
struct Dates {
    struct Start {
        uint16_t id;
        Place at;   // of its date, 0: none
        Record date;
    } start[kRead + 1];
    unsigned n = 0;

    Start* of(uint16_t id) {
        for (unsigned i = 0; i < n; ++i)
            if (start[i].id == id) return &start[i];
        return nullptr;
    }
    void want(uint16_t id) {
        if (!of(id)) start[n++] = {id, 0, Record()};
    }
    bool utc(const Record& r, int64_t* ms, walltime::From* from) {
        const Start* s = of(r.start);
        if (!s || !s->at) return false;
        *ms = laps::utcOf(s->date) + (int64_t)r.ms - s->date.ms;
        *from = (walltime::From)s->date.more;
        return true;
    }
};

// From one item to the next, if that is known.
bool lasted(Dates& dates, const Record& r, const Record& next, int64_t* ms) {
    if (r.start == next.start) return *ms = (int64_t)next.ms - r.ms, *ms >= 0;
    // Only one that says how its start ended can go on into another.
    const modes::Mode mode = modes::nowOf(r).mode;
    int64_t a, b;
    walltime::From from;
    if ((mode != modes::Mode::Off && mode != modes::Mode::Unknown) || !dates.utc(r, &a, &from) || !dates.utc(next, &b, &from)) return false;
    return *ms = b - a, *ms >= 0;
}

void item(const Placed& p, const Placed& newer, Dates& dates, const Head* last, char (&out)[kPartCap]) {
    const modes::Now n = modes::nowOf(p.r);
    const modes::Battery& b = n.battery;
    walltime::From from = walltime::From::None;
    int64_t utc = 0, forMs = 0;
    const bool dated = dates.utc(p.r, &utc, &from), ended = newer.at && lasted(dates, p.r, newer.r, &forMs);
    const char* why = p.r.kind == Kind::Mode ? kWhys[(int)n.why] : nullptr;
    char seat[16] = "", seen[48] = "", saving[32] = "";
    if (p.r.kind == Kind::Battery)
        snprintf(saving, sizeof saving, ",\"saving\":[%s%s%s]", n.savings & plan::kGps ? "\"gps\"" : "",
                 (n.savings & plan::kGps) && (n.savings & plan::kCable) ? "," : "", n.savings & plan::kCable ? "\"cable\"" : "");
    if (why && n.why == modes::Why::Signal) snprintf(seat, sizeof seat, ",\"seat\":%u", n.seat);
    if (last) {
        const bool known = last->seen && last->start == p.r.start && last->seenMs >= p.r.ms;
        snprintf(seen, sizeof seen, ",\"last\":true,\"seen_ms\":%s", number(known, (int64_t)last->seenMs - p.r.ms).s);
    }
    snprintf(out, sizeof out,
             "{\"at\":%lu,\"boot\":%u,\"ms\":%lu,\"utc\":%s,\"from\":%s,\"mode\":\"%s\",\"why\":%s%s%s%s,\"for_ms\":%s,"
             "\"mv\":%s,\"pct\":%s,\"temp_c\":%s,\"charging\":%s%s%s}",
             (unsigned long)p.at, p.r.start, (unsigned long)p.r.ms, number(dated, utc).s, walltime::fromJson(from), kModes[(int)n.mode],
             why ? "\"" : "", why ? why : "null", why ? "\"" : "", seat, number(ended, forMs).s, number(b.mv, b.mv).s,
             number(b.pct >= 0, b.pct).s, number(b.haveTemp, b.tempC).s, !b.mv ? "null" : b.charging ? "true" : "false", saving, seen);
}

}  // namespace

bool answer(Log* log, const Head& head, long before, Out& out) {
    char text[kPartCap];
    snprintf(text, sizeof text, "{%s\"log\":{\"works\":%s,\"all\":%s,\"newest\":%lu}", head.whose, log ? "true" : "false", head.all ? "true" : "false",
             (unsigned long)head.newest);
    struct Work {
        Placed got[kRead];
        Dates dates;
    };
    std::unique_ptr<Work> work;
    if (before >= 0 && log) {
        work.reset(new (std::nothrow) Work);
        if (!work) return false;
    }
    out.add(text);
    if (!work) return out.add("}"), true;

    out.add(",\"items\":[");
    Place at = (Place)before;
    Placed newer;   // the item before this one; at 0: none, or something is missing between them
    unsigned items = 0;
    bool any = false, more = true;
    auto part = [&](const char* s) {
        if (any) out.add(",");
        out.add(s);
        any = true;
    };
    // How long the first one lasted, the end of the answer before it tells.
    if (at && log->read(laps::after(at), &newer, 1) < 0) return false;
    if (newer.at != at) newer.at = 0;
    while (more) {
        const int got = log->read(at, work->got, kRead);
        if (got < 0) return false;
        const unsigned n = (unsigned)got;
        more = n == kRead;
        Dates& dates = work->dates;
        dates.n = 0;
        if (newer.at) dates.want(newer.r.start);
        for (unsigned i = 0; i < n; ++i) dates.want(work->got[i].r.start);
        const bool read = log->all([](void* me, Place place, const Record& r) {
            Dates::Start* s = r.kind == Kind::Date ? ((Dates*)me)->of(r.start) : nullptr;
            if (s && place > s->at) s->at = place, s->date = r;
        }, &dates);
        if (!read) return false;
        for (unsigned i = 0; i < n; ++i) {
            const Placed& p = work->got[i];
            if (items == kItems) {
                more = true;
                break;
            }
            if (at && !log->joined(at, p.at)) part("{\"gap\":true}"), newer.at = 0;
            at = p.at;
            if (p.r.kind != Kind::Mode && p.r.kind != Kind::Battery) continue;
            item(p, newer, dates, !before && !items ? &head : nullptr, text);
            part(text);
            newer = p;
            ++items;
        }
        if (items == kItems) break;
    }
    out.add(more ? "],\"more\":true}" : "],\"more\":false}");
    return true;
}

}  // namespace modejson
