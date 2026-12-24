#include "lap_copy.h"

#include <string.h>

namespace base {

using laps::Kind;
using laps::Place;
using laps::Record;

namespace {

// The place before this one: a block's places are 0 to 254 in the last byte.
Place below(Place at) { return at % 256 ? at - 1 : at - 2; }
static_assert(laps::kPerBlock == 255, "as below() counts");

}  // namespace

// The place on the timer of the record at this place here, 0: not one of a
// row (a From is none itself).
Place LapCopy::Row::step(Place at, const Record& r) {
    if (at / 256 != block) block = at / 256, next = 0;
    if (r.kind == Kind::From) {
        area = r.start;
        next = r.low ? 0 : r.ms;
        return 0;
    }
    const Place now = next;
    if (next) next = below(next);
    return now;
}

LapCopy::Area* LapCopy::areaOf(uint16_t id, bool make) {
    for (unsigned i = 0; i < areas_; ++i)
        if (area_[i].id == id) return &area_[i];
    if (!make || areas_ == kAreas) return nullptr;
    area_[areas_] = {id, 0};
    return &area_[areas_++];
}

const LapCopy::Span* LapCopy::spanAt(uint16_t area, Place at) const {
    for (unsigned i = 0; i < spans_; ++i)
        if (span_[i].area == area && span_[i].first <= at && at <= span_[i].last) return &span_[i];
    return nullptr;
}

// Both ends count. Joined with those it touches.
void LapCopy::cover(uint16_t area, Place first, Place last, unsigned laps, unsigned records) {
    if (first > last || (spanAt(area, first) && spanAt(area, first) == spanAt(area, last))) return;
    Span s = {area, first, last, (uint16_t)laps, (uint16_t)records};
    for (unsigned i = 0; i < spans_;) {
        const Span& o = span_[i];
        if (o.area != area || (s.first && below(s.first) > o.last) || (o.first && below(o.first) > s.last)) {
            ++i;
            continue;
        }
        if (o.first < s.first) s.first = o.first;
        if (o.last > s.last) s.last = o.last;
        s.laps = (uint16_t)(s.laps + o.laps), s.records = (uint16_t)(s.records + o.records);
        span_[i] = span_[--spans_];
    }
    if (spans_ == kSpans) {   // the oldest is asked for again
        unsigned low = 0;
        for (unsigned i = 1; i < spans_; ++i)
            if (span_[i].last < span_[low].last) low = i;
        span_[low] = span_[--spans_];
    }
    span_[spans_++] = s;
}

// All of it from the flash: what was cleared first, as it decides about the rest.
bool LapCopy::index() {
    areas_ = spans_ = 0;
    rowNext_ = 0;
    bool forgotten = false;
    struct Pass {
        LapCopy* me;
        Row row;
        bool* forgotten;
    } pass = {this, Row(), &forgotten};
    const bool read = store_.all([](void* p, Place at, const Record& r) {
        Pass& s = *(Pass*)p;
        const Place place = s.row.step(at, r);
        if (!place && r.kind != Kind::From) return;
        Area* a = s.me->areaOf(s.row.area, true);
        if (a && place && r.kind == Kind::Cleared && r.ms > a->cleared) a->cleared = r.ms;
    }, &pass);
    pass.row = Row();
    const bool again = read && store_.all([](void* p, Place at, const Record& r) {
        Pass& s = *(Pass*)p;
        const Place place = s.row.step(at, r);
        if (!place && r.kind != Kind::From) return;
        const Area* a = s.me->areaOf(s.row.area, false);
        if (!a) return;
        auto cover = [&](Place first, Place last, unsigned laps, unsigned records) {
            if (last <= a->cleared) return void(*s.forgotten = true);
            if (first <= a->cleared) first = laps::after(a->cleared);
            s.me->cover(a->id, first, last, laps, records);
        };
        if (place) cover(place, place, r.kind == Kind::Pass, 1);
        else if (r.low) {
            if (below(r.ms) > a->cleared) s.me->cover(a->id, 0, below(r.ms), 0, 0);
        } else if (r.number) cover(laps::after(r.ms), below(r.ms + r.number), 0, 0);
    }, &pass);
    if (forgotten) wipeAt_ = 1;
    return again;
}

bool LapCopy::begin(laps::Flash& flash, uint32_t random) {
    *this = LapCopy();
    return store_.begin(flash, random) && index();
}

// What of the newest records of one area stays for certain: with less than
// all of the ring, those that push each other out settle.
unsigned LapCopy::share() const {
    const unsigned blocks = store_.blocks();
    return (blocks > 4 ? blocks - 3 : 1) * (laps::kPerBlock - 5) / (areas_ ? areas_ : 1);
}

bool LapCopy::put(const Record& r) {
    if (store_.write(r) == laps::Store::Wrote::Yes) return true;
    failed_ = true;
    rowNext_ = 0;
    return false;
}

bool LapCopy::putFrom(uint16_t area, Place first, uint32_t above, bool end) {
    rowNext_ = 0;
    Record r;
    r.kind = Kind::From;
    r.start = area;
    r.ms = first;
    r.number = (uint16_t)above;
    r.low = end;
    return put(r);
}

LapCopy::Next LapCopy::add(const gate::SavedPage& p) {
    constexpr Next kFailed = {false, 0, true};
    if (!works() || (!p.count && !p.before)) return {};   // it has none
    if (store_.room() < p.count + 3u) return {true, p.before};   // and a From or two
    Area* a = areaOf(p.area, true);
    if (!a) return {};
    if (!p.count) {
        if (p.before && below(p.before) > a->cleared) {
            if (!putFrom(p.area, p.before, 0, true)) return kFailed;
            cover(p.area, 0, below(p.before), 0, 0);
        }
        return {};
    }
    Place at = p.first;
    unsigned n = 0;
    for (Place next = at; n < p.count && next > a->cleared && !spanAt(p.area, next); ++n) next = below(next);
    const uint32_t above = p.before ? p.before - p.first : 0;   // 1: it is the one right before
    const bool gap = above && laps::after(p.first) < p.before && p.first > a->cleared;
    if (n || gap) {
        if (rowArea_ != p.area || rowNext_ != at || gap || store_.blockNext()) {
            if (!putFrom(p.area, at, above, false)) return kFailed;
            if (gap) cover(p.area, laps::after(at), below(p.before), 0, 0);
        }
        for (unsigned k = 0; k < n; ++k, at = below(at)) {
            if (store_.blockNext() && !putFrom(p.area, at, 0, false)) return kFailed;
            const uint32_t failures = store_.failures();
            if (!put(p.records[k])) return kFailed;
            if (failures != store_.failures()) {   // it went further on, in another block maybe
                rowNext_ = 0;
                failed_ = true;
                return kFailed;
            }
            rowArea_ = p.area;
            rowNext_ = below(at);
            cover(p.area, at, at, p.records[k].kind == Kind::Pass, 1);
            if (p.records[k].kind == Kind::Cleared && p.records[k].ms > a->cleared) {
                a->cleared = p.records[k].ms;
                if (!index()) return kFailed;
                a = areaOf(p.area, true);
                rowArea_ = p.area, rowNext_ = below(at);
            }
        }
    }
    const Span* s = spanAt(p.area, p.first);
    if (!s || !s->first || below(s->first) <= a->cleared) return {};
    // Further down only for as much as always has room, or as long as it
    // costs nothing: what came first goes first, and that may be newer.
    unsigned newer = 0;
    for (unsigned i = 0; i < spans_; ++i)
        if (span_[i].area == p.area && span_[i].last >= s->first) newer += span_[i].records;
    if (newer >= share() && store_.full()) return {};
    return {true, s->first};
}

// Overwrites what is forgotten in one block, a few records at a time and the
// last ones first: the places of those before them still count from their
// row's beginning.
bool LapCopy::wipe() {
    struct Look {
        LapCopy* me;
        uint32_t want, found = 0;
        Row row;
        uint8_t bits[32] = {};
        bool any = false;
    } look = {this, wipeAt_, 0, Row(), {}, false};
    const bool read = store_.all([](void* p, Place at, const Record& r) {
        Look& s = *(Look*)p;
        const Place place = s.row.step(at, r);
        if (at / 256 < s.want || (s.found && at / 256 != s.found)) return;
        const Area* a = s.me->areaOf(s.row.area, false);
        if (!a || (!place && r.kind != Kind::From)) return;
        const Place top = place ? place : r.low ? below(r.ms) : r.ms;
        if (top > a->cleared) return;
        s.found = at / 256;
        s.bits[at % 256 / 8] |= (uint8_t)(1 << at % 8);
        s.any = true;
    }, &look);
    if (!read) return false;
    if (!look.any) return wipeAt_ = 0, true;
    wipeAt_ = look.found;
    unsigned n = 0;
    for (unsigned slot = laps::kPerBlock; slot-- && n < kWipes;) {
        if (!(look.bits[slot / 8] >> slot % 8 & 1)) continue;
        if (!store_.blank(look.found * 256 + slot)) return false;
        ++n;
    }
    return true;
}

void LapCopy::tick(uint32_t nowMs, bool mayErase) {
    if (!works()) return;
    if (failed_) {
        if (!failedMs_) failedMs_ = nowMs ? nowMs : 1;
        if (nowMs - failedMs_ < kFailedMs) return;
        failed_ = false, failedMs_ = 0;
    }
    if (wipeAt_) {
        failed_ = !wipe();
        return;
    }
    if (!mayErase || !store_.wantsErase(1)) return;
    failed_ = !store_.eraseOne();
    failed_ |= !index();   // the oldest may have gone
}

unsigned LapCopy::laps(uint16_t area) const {
    unsigned n = 0;
    for (unsigned i = 0; i < spans_; ++i)
        if (span_[i].area == area) n += span_[i].laps;
    return n;
}

Place LapCopy::newest(uint16_t area) const {
    Place at = 0;
    for (unsigned i = 0; i < spans_; ++i)
        if (span_[i].area == area && span_[i].last > at) at = span_[i].last;
    return at;
}

bool LapCopy::whole(uint16_t area) const {
    const Place at = newest(area);
    const Span* s = at ? spanAt(area, at) : nullptr;
    return !at || !s->first || below(s->first) <= forgotten(area);
}

Place LapCopy::forgotten(uint16_t area) const {
    for (unsigned i = 0; i < areas_; ++i)
        if (area_[i].id == area) return area_[i].cleared;
    return 0;
}

unsigned LapCopy::read(uint16_t area, Place before, Lap* out, unsigned n) {
    struct Look {
        uint16_t area;
        Place before, cleared;
        Lap* out;
        unsigned n, have;
        Row row;
    } look = {area, before, forgotten(area), out, n, 0, Row()};
    const bool read = store_.all([](void* p, Place at, const Record& r) {
        Look& s = *(Look*)p;
        const Place place = s.row.step(at, r);
        if (!place || s.row.area != s.area || place <= s.cleared || (s.before && place >= s.before)) return;
        unsigned i = s.have;
        while (i && s.out[i - 1].at < place) --i;
        if (i == s.n || (i && s.out[i - 1].at == place)) return;   // two of one: it came twice
        const unsigned last = s.have < s.n ? s.have++ : s.n - 1;
        for (unsigned k = last; k > i; --k) s.out[k] = s.out[k - 1];
        s.out[i] = {place, r};
    }, &look);
    return read ? look.have : 0;
}

bool LapCopy::all(uint16_t area, void (*f)(void* me, Place at, const Record& r), void* me) {
    struct Look {
        uint16_t area;
        void (*f)(void* me, Place at, const Record& r);
        void* me;
        Row row;
    } look = {area, f, me, Row()};
    return store_.all([](void* p, Place at, const Record& r) {
        Look& s = *(Look*)p;
        const Place place = s.row.step(at, r);
        if (place && s.row.area == s.area) s.f(s.me, place, r);
    }, &look);
}

}  // namespace base
