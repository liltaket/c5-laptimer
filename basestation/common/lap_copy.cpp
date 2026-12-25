#include "lap_copy.h"

#include <algorithm>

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
// row (a From or an Owner is none itself).
Place LapCopy::Row::step(Place at, const Record& r) {
    if (at / 256 != block) block = at / 256, next = 0;
    if (r.kind == Kind::From || r.kind == Kind::Owner) {
        area = r.start;
        next = r.kind == Kind::Owner || r.low ? 0 : r.ms;
        return 0;
    }
    const Place now = next;
    if (next) next = below(next);
    return now;
}

LapCopy::Area* LapCopy::find(uint16_t id) {
    for (unsigned i = 0; i < areas_; ++i)
        if (area_[i].id == id) return &area_[i];
    return nullptr;
}

LapCopy::Area* LapCopy::make(uint16_t id, Place from) {
    if (areas_ == kAreas) return nullptr;
    area_[areas_] = {id, 0, 0, from, from, 0};
    return &area_[areas_++];
}

void LapCopy::drop(uint16_t id) {
    if (Area* a = find(id)) *a = area_[--areas_];
    for (unsigned i = 0; i < spans_;)
        if (span_[i].area == id) span_[i] = span_[--spans_];
        else ++i;
    if (boundArea_ == id) boundArea_ = 0;
}

uint16_t LapCopy::areaOf(uint32_t timer, uint16_t said) const {
    const Area* last = nullptr;
    for (unsigned i = 0; i < areas_; ++i) {
        const Area& a = area_[i];
        if (said && a.id == said && a.timer && timer && a.timer != timer) return 0;
        if (timer && a.timer == timer && (!last || a.last > last->last)) last = &a;
    }
    return said ? said : last ? last->id : 0;
}

LapCopy::Full LapCopy::full() {
    const Full f = full_;
    full_ = Full();
    return f;
}

// Where that area's records go. Null: nowhere, or that could not be written (failed_).
LapCopy::Area* LapCopy::place(uint16_t id, uint32_t timer) {
    Area* const here = find(id);
    const bool other = here && here->timer && timer && here->timer != timer;   // two timers with the same number for theirs
    if (here && !other) return here;
    if (other || areas_ == kAreas) {
        uint32_t held[Timers::kMost];
        const int n = timers_ ? timers_->pairedIds(held) : -1;
        // One that is not known to be anybody's is no paired timer's once the
        // areas of all the others are known.
        bool known = true;
        for (int i = 0; i < n; ++i) known &= held[i] == timer || areaOf(held[i], 0);
        Area* go = nullptr;
        for (unsigned i = 0; n >= 0 && i < areas_; ++i) {
            Area& a = area_[i];
            if ((other && &a != here) || (a.timer ? std::find(held, held + n, a.timer) != held + n : !known)) continue;
            if (!go || a.last < go->last) go = &a;
        }
        if (!go) {
            if (refused_ != id) full_ = {id, 0, 0};
            refused_ = id;
            return nullptr;
        }
        const Full gone = {id, go->id, go->timer};
        if (!putOwner(*go, true)) return nullptr;
        drop(gone.gone);
        full_ = gone;
    }
    refused_ = 0;
    return make(id, laps::after(store_.newest()));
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
    boundArea_ = 0;
    bool forgotten = false;
    struct Pass {
        LapCopy* me;
        Row row;
        bool* forgotten;
    } pass = {this, Row(), &forgotten};
    const bool read = store_.all([](void* p, Place at, const Record& r) {
        Pass& s = *(Pass*)p;
        const Place place = s.row.step(at, r);
        if (!place && r.kind != Kind::From && r.kind != Kind::Owner) return;
        if (r.kind == Kind::Owner && r.low) return s.me->drop(r.start);
        Area* a = s.me->find(s.row.area);
        if (!a && !(a = s.me->make(s.row.area, at))) return;
        a->last = at;
        if (r.kind == Kind::Owner) a->timer = r.ms, a->said = at / 256;
        if (place && r.kind == Kind::Cleared && r.ms > a->cleared) a->cleared = r.ms;
    }, &pass);
    pass.row = Row();
    indexed_ = read && store_.all([](void* p, Place at, const Record& r) {
        Pass& s = *(Pass*)p;
        const Place place = s.row.step(at, r);
        if (!place && r.kind != Kind::From) return;
        const Area* a = s.me->find(s.row.area);
        if (!a) return;
        // Given up, or not: what was forgotten is overwritten.
        if (at < a->from) return void(*s.forgotten |= place && place <= a->cleared);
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
    if (!indexed_) areas_ = spans_ = 0;
    failed_ |= !indexed_;
    return indexed_;
}

bool LapCopy::begin(laps::Flash& flash, uint32_t random, Timers* timers) {
    *this = LapCopy();
    timers_ = timers;
    return flash.size() <= kMostBlocks * laps::kBlock && store_.begin(flash, random) && index();
}

// What of the newest records of one area stays for certain: with less than
// all of the ring, those that push each other out settle.
unsigned LapCopy::share() const {
    const unsigned blocks = store_.blocks();
    return (blocks > 4 ? blocks - 3 : 1) * (laps::kPerBlock - 5 - areas_) / (areas_ ? areas_ : 1);
}

bool LapCopy::put(const Record& r) {
    if (store_.write(r) == laps::Store::Wrote::Yes) return true;
    failed_ = true;
    rowNext_ = 0;
    return false;
}

bool LapCopy::putOwner(Area& a, bool gone) {
    rowNext_ = 0;
    Record r;
    r.kind = Kind::Owner;
    r.start = a.id;
    r.ms = a.timer;
    r.low = gone;
    if (!put(r)) return false;
    a.last = store_.newest();
    a.said = a.last / 256;
    return true;
}

bool LapCopy::putFrom(Area& a, Place first, uint32_t above, bool end) {
    while (a.timer && (store_.blockNext() || a.said != store_.newest() / 256))
        if (!putOwner(a, false)) return false;
    rowNext_ = 0;
    Record r;
    r.kind = Kind::From;
    r.start = a.id;
    r.ms = first;
    r.number = (uint16_t)above;
    r.low = end;
    if (!put(r)) return false;
    a.last = store_.newest();
    // A place there that did not take it can have moved it to the next block.
    return !a.timer || a.said == a.last / 256 || (failed_ = true, false);
}

LapCopy::Next LapCopy::add(const gate::SavedPage& p, uint32_t timer) {
    constexpr Next kFailed = {false, 0, true, false};
    if (!store_.ready()) return {};
    if (!indexed_) return kFailed;
    if (!p.count && !p.before) return {};   // it has none
    if (store_.room() < p.count + 6u) return {true, p.before};   // and what goes, an Owner or three, a From or two
    Area* a = place(p.area, timer);
    if (!a) return failed_ ? kFailed : Next{false, 0, false, true};
    if (timer && !a->timer) {
        a->timer = timer;
        if (!putOwner(*a, false)) return a->timer = 0, kFailed;
    }
    if (!p.count) {
        if (p.before && below(p.before) > a->cleared) {
            if (!putFrom(*a, p.before, 0, true)) return kFailed;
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
            if (!putFrom(*a, at, above, false)) return kFailed;
            if (gap) cover(p.area, laps::after(at), below(p.before), 0, 0);
        }
        for (unsigned k = 0; k < n; ++k, at = below(at)) {
            if (store_.blockNext() && !putFrom(*a, at, 0, false)) return kFailed;
            const uint32_t failures = store_.failures();
            if (!put(p.records[k])) return kFailed;
            if (failures != store_.failures()) {   // it went further on, in another block maybe
                rowNext_ = 0;
                failed_ = true;
                return kFailed;
            }
            rowArea_ = p.area;
            rowNext_ = below(at);
            a->last = store_.newest();
            if (boundArea_ == p.area) bound(a->last, at);
            cover(p.area, at, at, p.records[k].kind == Kind::Pass, 1);
            if (p.records[k].kind == Kind::Cleared && p.records[k].ms > a->cleared) {
                a->cleared = p.records[k].ms;
                if (!index()) return kFailed;
                if (!(a = find(p.area))) return kFailed;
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
        const Area* a = s.me->find(s.row.area);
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
    if (!store_.ready()) return;
    if (failed_) {
        if (!failedMs_) failedMs_ = nowMs ? nowMs : 1;
        if (nowMs - failedMs_ < kFailedMs) return;
        failed_ = false, failedMs_ = 0;
    }
    if (!indexed_) return void(index());
    if (wipeAt_) {
        failed_ = !wipe();
        return;
    }
    if (!mayErase || !store_.wantsErase(1)) return;
    failed_ = !store_.eraseOne();
    index();   // the oldest may have gone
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

// The record at this place here is that one on its timer.
void LapCopy::bound(Place at, Place place) {
    const uint32_t block = at / 256;
    if (!bounds_ || bound_[bounds_ - 1].block != block) bound_[bounds_++] = {block, place, place};
    Bound& b = bound_[bounds_ - 1];
    b.first = std::min(b.first, place), b.last = std::max(b.last, place);
}

// Which blocks have what of that area. False: it could not be read.
bool LapCopy::bounds(uint16_t area) {
    if (boundArea_ == area) return true;
    bounds_ = 0;
    boundArea_ = 0;
    if (!all(area, [](void* me, Place at, Place place, const Record&) { ((LapCopy*)me)->bound(at, place); }, this)) return false;
    boundArea_ = area;
    return true;
}

// Of the blocks that hold the newest ones first, and no more than it takes.
int LapCopy::read(uint16_t area, Place before, Lap* out, unsigned n) {
    struct Look {
        Place before, cleared;
        Lap* out;
        unsigned n, have;
    } look = {before, forgotten(area), out, n, 0};
    if (!works() || !bounds(area)) return -1;
    static_assert(kMostBlocks <= 32);
    for (uint32_t seen = 0;;) {
        const Bound* next = nullptr;
        for (unsigned i = 0; i < bounds_; ++i) {
            const Bound& b = bound_[i];
            if (!(seen >> i & 1) && b.last > look.cleared && (!before || b.first < before) && (!next || b.last > next->last)) next = &b;
        }
        if (!next || (look.have == n && next->last <= out[n - 1].at)) return (int)look.have;
        seen |= 1u << (next - bound_);
        const bool read = all(area, [](void* p, Place, Place place, const Record& r) {
            Look& s = *(Look*)p;
            if (place <= s.cleared || (s.before && place >= s.before)) return;
            unsigned i = s.have;
            while (i && s.out[i - 1].at < place) --i;
            if (i == s.n || (i && s.out[i - 1].at == place)) return;   // two of one: it came twice
            const unsigned last = s.have < s.n ? s.have++ : s.n - 1;
            for (unsigned k = last; k > i; --k) s.out[k] = s.out[k - 1];
            s.out[i] = {place, r};
        }, &look, next->block * 256);
        if (!read) return -1;
    }
}

// at: where it is here, place: on its timer. block: as Store::all().
bool LapCopy::all(uint16_t area, void (*f)(void* me, Place at, Place place, const Record& r), void* me, Place block) {
    const Area* a = find(area);
    struct Look {
        uint16_t area;
        Place from;
        void (*f)(void* me, Place at, Place place, const Record& r);
        void* me;
        Row row;
    } look = {area, a ? a->from : 0, f, me, Row()};
    if (!works()) return false;
    return !a || store_.all([](void* p, Place at, const Record& r) {
        Look& s = *(Look*)p;
        const Place place = s.row.step(at, r);
        if (place && s.row.area == s.area && at >= s.from) s.f(s.me, at, place, r);
    }, &look, block);
}

bool LapCopy::all(uint16_t area, void (*f)(void* me, Place at, const Record& r), void* me) {
    struct To {
        void (*f)(void* me, Place at, const Record& r);
        void* me;
    } to = {f, me};
    return all(area, [](void* p, Place, Place place, const Record& r) { ((To*)p)->f(((To*)p)->me, place, r); }, &to);
}

}  // namespace base
