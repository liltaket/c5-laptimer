#include "splits.h"

#include <string.h>

#include <new>

namespace course {

namespace {

// The lap timer's clock goes round after 49.7 days.
bool before(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }

uint32_t root(uint32_t v) {
    uint32_t r = 0;
    for (uint32_t bit = 1u << 15; bit; bit >>= 1)
        if ((r | bit) * (r | bit) <= v) r |= bit;
    return r;
}

// But for n: whether there is something to tell.
bool same(const Lap& a, const Lap& b) {
    if (a.startMs != b.startMs || a.from != b.from || a.seat != b.seat || a.mhz != b.mhz || a.signal != b.signal ||
        a.open != b.open || a.settled != b.settled || a.gone != b.gone)
        return false;
    if (!a.open && (a.endMs != b.endMs || a.to != b.to)) return false;
    for (unsigned i = 0; i < kTimers - 1; ++i)
        if (a.at[i] != b.at[i] || a.atMs[i] != b.atMs[i]) return false;
    return !memcmp(a.offCm, b.offCm, sizeof a.offCm);
}

}  // namespace

bool Course::valid() const {
    if (!n) return true;
    if (n < 2 || n > kTimers) return false;
    for (unsigned i = 0; i < n; ++i) {
        const Timer& t = timers[i];
        if ((i && !t.id) || t.dm > kLongest || !memchr(t.name, 0, sizeof t.name)) return false;
        for (unsigned k = 0; k < i; ++k)
            if (timers[k].id == t.id) return false;
    }
    return true;
}

bool Course::sameTimers(const Course& o) const {
    if (n != o.n) return false;
    for (unsigned i = 0; i < n; ++i)
        if (timers[i].id != o.timers[i].id) return false;
    return true;
}

bool Splits::set(const Course& c) {
    if (c.n && !reserve()) return false;
    if (!course_.sameTimers(c)) fresh();
    course_ = c;
    ++n_;
    if (!c.n) release();
    return true;
}

bool Splits::reserve() {
    if (all_) return true;
    void* p = memory_.take(sizeof(All));
    if (p) all_ = new (p) All;
    return p;
}

void Splits::release() {
    if (all_) memory_.give(all_);
    all_ = nullptr;
}

void Splits::fresh() {
    ++starts_;
    held_ = count_ = 0;
    if (all_)
        for (Chain& c : all_->before) c = Chain();
    memset(heard_, 0, sizeof heard_);
    haveFloor_ = haveLatest_ = due_ = false;
}

int Splits::placeOf(uint32_t timer) const {
    for (unsigned i = 0; i < course_.n; ++i)
        if (course_.timers[i].id == timer) return (int)i;
    return -1;
}

void Splits::passed(const Pass& told) {
    Pass p = told;
    const int place = placeOf(p.timer);
    if (place < 0 || p.seat >= kSeats) return;
    Held* const passes = all_->passes;
    for (unsigned i = 0; i < held_; ++i) {
        const Held& h = passes[i];
        if (!h.of((unsigned)place, p)) continue;
        // Read from the timer once more, by one that was not there when it was flown.
        if (!p.mhz && !p.either && h.seat == p.seat) p.mhz = h.mhz;
        if (h.ms == p.ms && h.mhz == p.mhz && h.seat == p.seat && h.offCm == p.offCm) return;
        memmove(passes + i, passes + i + 1, (--held_ - i) * sizeof *passes);
        break;
    }
    if (haveFloor_ && !before(floorMs_, p.ms)) {
        ++tooLate_;
        return;
    }
    if (held_ == kPasses) {
        dropOldest();
        if (!before(floorMs_, p.ms)) {
            ++tooLate_;
            return;
        }
    }
    unsigned at = held_;
    while (at && before(p.ms, passes[at - 1].ms)) --at;
    memmove(passes + at + 1, passes + at, (held_ - at) * sizeof *passes);
    passes[at] = {p.ms, p.id, p.offCm, p.mhz, (uint16_t)(p.boot % 1024), (uint16_t)place, p.seat};
    ++held_;
    if (!place && (!haveLatest_ || before(latestMs_, p.ms))) haveLatest_ = true, latestMs_ = p.ms;
    due_ = true;
}

bool Splits::out(const Held& h) const {
    Pass p;
    p.timer = course_.timers[h.place].id;
    p.id = h.id, p.boot = h.boot, p.ms = h.ms, p.offCm = h.offCm, p.mhz = h.mhz, p.seat = h.seat;
    return rules_.out(p);
}

void Splits::dropOldest() {
    Held* const passes = all_->passes;
    const Held p = passes[0];
    if (!p.place && !out(p)) step(all_->before[p.seat], p, rules_.at(p.ms));
    haveFloor_ = true;
    floorMs_ = p.ms;
    memmove(passes, passes + 1, --held_ * sizeof *passes);
}

void Splits::heard(uint32_t timer, uint32_t ms) {
    const int place = placeOf(timer);
    if (place < 0 || (heard_[place] && !before(heardMs_[place], ms))) return;
    // It comes many times a second: only what it changes is a reason to make the laps again.
    if (!place) {
        if (!haveLatest_ || before(latestMs_, ms)) {
            const Rules::Part now = rules_.at(ms);
            due_ |= haveLatest_ && now.no != rules_.at(latestMs_).no;
            for (unsigned i = 0; i < count_ && !due_; ++i)
                due_ = all_->laps[i].open && !all_->laps[i].gone && now.maxLapMs && ms - all_->laps[i].startMs > now.maxLapMs;
            haveLatest_ = true, latestMs_ = ms;
        }
    } else {
        for (unsigned i = 0; i < count_ && !due_; ++i)
            due_ = !all_->laps[i].open && !all_->laps[i].gone && !before(ms, all_->laps[i].endMs) && (!heard_[place] || before(heardMs_[place], all_->laps[i].endMs));
    }
    heard_[place] = true;
    heardMs_[place] = ms;
}

// The page's: flown() in practice, roundView() in a round (web/index.html).
Splits::Makes Splits::step(Chain& c, const Held& p, const Rules::Part& part) {
    const bool first = !c.on || c.part != part.no;
    Makes makes = Makes::Nothing;
    if (first) {
        if (part.signal) {
            if (p.ms - part.fromMs < part.minLapMs) return makes;
            makes = Makes::SignalLap;
        }
    } else {
        const uint32_t gap = p.ms - c.last.ms;
        if (gap < part.minLapMs) return makes;
        // On another channel it may be another drone.
        if ((!part.maxLapMs || gap <= part.maxLapMs) && (c.last.mhz == p.mhz || !c.last.mhz || !p.mhz)) makes = Makes::Lap;
    }
    c.on = true;
    c.part = part.no;
    c.last = p;
    return makes;
}

void Splits::work() {
    if (!due_) return;
    due_ = false;
    if (!course_.n) return;
    for (unsigned i = 0; i < count_; ++i) all_->laps[i].seen = false;
    for (unsigned s = 0; s < kSeats; ++s) seat(s);
    for (unsigned i = 0; i < count_; ++i) {
        Lap& l = all_->laps[i];
        // One that is still open would be so for ever: nothing ends it any more.
        if (l.seen || l.gone || (!l.open && haveFloor_ && !before(floorMs_, l.startMs))) continue;
        l.gone = true;
        l.n = ++n_;
    }
}

void Splits::seat(unsigned s) {
    Chain c = all_->before[s];
    for (unsigned i = 0; i < held_; ++i) {
        const Held& p = all_->passes[i];
        if (p.seat != s || p.place || out(p)) continue;
        const Held from = c.last;
        const Rules::Part part = rules_.at(p.ms);
        switch (step(c, p, part)) {
        case Makes::Lap: lap(&from, from.ms, &p, s, from.mhz ? p.mhz : 0); break;
        case Makes::SignalLap: lap(nullptr, part.fromMs, &p, s, p.mhz); break;
        case Makes::Nothing: break;
        }
    }
    if (!c.on || !haveLatest_) return;
    const Rules::Part now = rules_.at(latestMs_);
    if (now.no != c.part || (now.maxLapMs && latestMs_ - c.last.ms > now.maxLapMs)) return;
    lap(&c.last, c.last.ms, nullptr, s, c.last.mhz);
}

void Splits::lap(const Held* from, uint32_t startMs, const Held* to, unsigned seat, uint16_t mhz) {
    if (haveFloor_ && !before(floorMs_, startMs)) return;   // some of it has fallen out
    Lap l;
    l.seat = (uint8_t)seat;
    l.mhz = mhz;
    l.startMs = startMs;
    l.signal = !from;
    l.open = !to;
    if (from) l.from = from->id, l.offCm[0] = from->offCm;
    if (to) l.to = to->id, l.endMs = to->ms, l.offCm[course_.n] = to->offCm;
    l.settled = to && mhz;
    for (unsigned t = 1; t < course_.n; ++t) {
        const bool all = to && heard_[t] && !before(heardMs_[t], to->ms);
        l.settled &= all;
        Why& at = l.at[t - 1];
        at = !mhz ? Why::Unknown : all ? Why::None : to ? Why::Waiting : Why::Flying;
        bool anybody = false;
        for (unsigned i = 0; mhz && i < held_; ++i) {
            const Held& p = all_->passes[i];
            if (p.place != t || (p.mhz && p.mhz != mhz) || !before(startMs, p.ms) || (to && !before(p.ms, to->ms))) continue;
            if (!p.mhz) {
                anybody = true;
                continue;
            }
            if (at == Why::Ok) {
                at = Why::Several;
                break;
            }
            at = Why::Ok;
            l.atMs[t - 1] = p.ms;
            l.offCm[t] = p.offCm;
        }
        if (anybody && at != Why::Several) at = Why::Unknown;
        if (at != Why::Ok) l.atMs[t - 1] = 0, l.offCm[t] = 0;
    }
    keep(l);
}

void Splits::keep(Lap& l) {
    Lap* const laps = all_->laps;
    l.seen = true;
    unsigned at = 0;
    while (at < count_ && (laps[at].seat != l.seat || laps[at].startMs != l.startMs)) ++at;
    if (at == count_) {
        if (count_ < kLaps) {
            ++count_;
        } else {
            // Never one that is being flown: nobody would hear how it ended.
            at = kLaps;
            for (unsigned i = 0; i < kLaps; ++i)
                if ((!laps[i].open || laps[i].gone) && (at == kLaps || before(laps[i].startMs, laps[at].startMs))) at = i;
            if (!l.open && before(l.startMs, laps[at].startMs)) return;
        }
        laps[at] = l;
        laps[at].n = ++n_;
    } else if (!same(laps[at], l)) {
        laps[at] = l;
        laps[at].n = ++n_;
    } else {
        laps[at].seen = true;
    }
}

const Lap* Splits::after(uint32_t n) const {
    const Lap* next = nullptr;
    for (unsigned i = 0; i < count_; ++i)
        if (all_->laps[i].n > n && (!next || all_->laps[i].n < next->n)) next = &all_->laps[i];
    return next;
}

Leg Splits::leg(const Lap& l, unsigned stretch) const {
    Leg out;
    // Another timer that saw it before one that comes earlier on the course,
    // or after one that comes later: one of the two is wrong.
    auto crossed = [&](unsigned t) {
        for (unsigned o = 1; o < course_.n; ++o)
            if (o != t && l.at[o - 1] == Why::Ok && (o < t ? !before(l.atMs[o - 1], l.atMs[t - 1]) : !before(l.atMs[t - 1], l.atMs[o - 1]))) return true;
        return false;
    };
    uint32_t ms[2] = {l.startMs, l.endMs};
    for (unsigned i = 0; i < 2; ++i) {
        const unsigned t = stretch + i;
        Why why = Why::Ok;
        if (!t) why = l.signal ? Why::Start : Why::Ok;
        else if (t == course_.n) why = l.open ? Why::Flying : Why::Ok;
        else if (why = l.at[t - 1]; why == Why::Ok) ms[i] = l.atMs[t - 1], why = crossed(t) ? Why::Order : Why::Ok;
        if (out.why = why; why != Why::Ok) return out;
    }
    out.ms = ms[1] - ms[0];
    const uint32_t dm = course_.timers[stretch].dm;
    if (!dm) {
        out.sure = out.ms >= kApartMs;
        return out;
    }
    const uint32_t a = l.offCm[stretch], b = l.offCm[stretch + 1], cm = dm * 10;
    const uint32_t off = a && b ? root(a * a + b * b) : 0;
    out.speed = true;
    out.cmps = (uint32_t)((cm * 1000ull + out.ms / 2) / out.ms);
    out.sure = out.cmps <= kFastest;
    out.offCmps = (uint32_t)(((uint64_t)out.cmps * off + cm / 2) / cm);
    out.speedSure = out.sure && off && off * 100 <= cm * kTellPct;
    out.board = out.speedSure && off * 100 <= cm * kBoardPct;
    return out;
}

Best Splits::best(unsigned stretch, bool (*mine)(void* me, const Lap& lap), void* me) const {
    Best b;
    if (stretch >= course_.n) return b;
    // The fastest one after `last`, the earlier of two alike first.
    struct Speed {
        uint32_t cmps, startMs;
    } last = {}, now = {};
    bool haveLast = false;
    auto after = [](const Speed& x, const Speed& y) { return x.cmps != y.cmps ? x.cmps < y.cmps : before(y.startMs, x.startMs); };
    for (;;) {
        bool any = false;
        for (unsigned i = 0; i < count_; ++i) {
            const Lap& l = all_->laps[i];
            if (l.gone || !l.settled || !mine(me, l)) continue;
            const Leg g = leg(l, stretch);
            if (g.why != Why::Ok || !g.sure) continue;
            if (!b.have || g.ms < b.ms || (g.ms == b.ms && before(l.startMs, b.msStart))) b.have = true, b.ms = g.ms, b.msStart = l.startMs;
            const Speed s = {g.cmps, l.startMs};
            if (g.board && (!haveLast || after(s, last)) && (!any || after(now, s))) any = true, now = s;
        }
        if (haveLast && (!any || (uint64_t)last.cmps * 100 <= (uint64_t)now.cmps * (100 + kAgainPct))) {
            b.haveSpeed = true, b.cmps = last.cmps, b.cmpsStart = last.startMs;
            return b;
        }
        if (!any) return b;
        haveLast = true, last = now;
    }
}

}  // namespace course
