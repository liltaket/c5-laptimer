#include "lap_saver.h"

namespace laps {
namespace {

constexpr uint32_t kDateEveryMs = 60000;   // how often the time is looked at
// Records of a start from one date to the next: each block has some, so the
// newest blocks are dated without the ones before them.
constexpr unsigned kDateAgain = 64;
static_assert(kDateAgain < kPerBlock / 2);
constexpr uint32_t kFailedGapMs = 10000;   // each try costs places

}  // namespace

bool Dates::due(uint32_t nowMs, Clock& from, Record* out) {
    if (asked_ && nowMs - askedMs_ < kDateEveryMs) return false;
    asked_ = true;
    askedMs_ = nowMs;
    if (from.date(out) && (!have_ || out->more > last_.more || (out->more == last_.more && apart(*out, last_) > kDateMovedMs))) return true;
    // The same again: whoever told it may be gone by now.
    return have_ && since_ >= kDateAgain && dateRecord(last_.start, nowMs, utcOf(last_) + (nowMs - last_.ms), last_.more, out);
}

bool Saver::begin(Flash& flash, uint32_t random) {
    if (!store_.begin(flash, random)) return false;
    for (unsigned i = 0; i < kAhead && store_.wantsErase(kAhead) && store_.eraseOne(); ++i) {}
    return true;
}

bool Saver::put(const Record& r) {
    const Store::Wrote w = store_.write(r);
    full_ = w == Store::Wrote::NoRoom;
    failed_ = w == Store::Wrote::Failed;
    if (w == Store::Wrote::Yes) dates_.wrote();
    return w == Store::Wrote::Yes;
}

// True if there was something to write, also when it could not be.
bool Saver::writeOne(uint32_t nowMs, Source& from) {
    Record r;
    const uint16_t next = from.nextPass();
    while (next_ != next && !from.pass(next_, &r)) ++next_, ++lost_;
    waiting_ = (uint16_t)(next - next_);
    if (waiting_) {
        if (put(r)) ++next_, --waiting_;
        return true;
    }
    if (lent_ != lentSaved_) {
        if (put(loanRecord(start_, lentMs_, lent_))) lentSaved_ = lent_;
        return true;
    }
    if (!ended_ && from.roundEnd(roundMs_, &r)) {
        ended_ = put(r);
        return true;
    }
    if (from.roundAfter(haveRound_ ? &roundMs_ : nullptr, &r)) {
        if (put(r)) haveRound_ = true, roundMs_ = r.ms, ended_ = false;
        return true;
    }
    if (!dates_.due(nowMs, from, &r)) return false;
    if (put(r)) dates_.saved(r);
    else dates_.askAgain();
    return true;
}

void Saver::askClear(Place upTo) {
    Place was = clearTo_;
    while (upTo > was && !clearTo_.compare_exchange_weak(was, upTo)) {}
}

void Saver::tick(uint32_t nowMs, Source& from, Quiet::May may) {
    if (!store_.ready() || !start_) return;
    if (from.lent() != lent_) lent_ = !lent_, lentMs_ = nowMs;
    if (failed_ && nowMs - failedMs_ < kFailedGapMs) return;
    failed_ = false;
    const bool wrote = writeOne(nowMs, from);
    if (failed_) failedMs_ = nowMs;
    if (wrote && !full_) return;
    Place to = clearTo_;
    if (to && !wrote) {
        const Store::Wrote w = store_.clear(to, start_);
        if (w == Store::Wrote::Yes) {
            clearTo_.compare_exchange_strong(to, 0);
            dates_.forget();   // it went with the rest, and the laps to come need it
            return;
        }
        if (w == Store::Wrote::Failed) {
            failed_ = true;
            failedMs_ = nowMs;
            return;
        }
    }
    // As short as a pass's write, so it waits for no quiet moment.
    if (store_.clearing() && !(wipeFailed_ && nowMs - wipeFailedMs_ < kFailedGapMs)) {
        wipeFailed_ = !store_.wipeSome();
        wipeFailedMs_ = nowMs;
        return;
    }
    if (may == Quiet::May::No || !store_.wantsErase(kAhead)) return;
    if (erased_ && nowMs - erasedMs_ < (may == Quiet::May::Yes ? kEraseGapMs : kSlowGapMs)) return;
    erased_ = true;
    erasedMs_ = nowMs;
    if (store_.eraseOne()) full_ = false;
}

Saved Saver::saved() const {
    Saved s;
    s.works = store_.ready();
    s.passes = store_.passes();
    s.waiting = waiting_;
    s.lost = lost_;
    s.full = full_;
    s.clearing = clearTo_ || store_.clearing();
    s.area = store_.area();
    s.newest = store_.newest();
    s.failures = store_.failures();
    return s;
}

}  // namespace laps
