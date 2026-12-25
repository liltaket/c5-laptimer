#include "mode_saver.h"

namespace modes {
namespace {

using laps::Kind;
using laps::Place;
using laps::Record;
using laps::Store;

constexpr uint32_t kMagic = 0xC5A11FE1;
constexpr uint32_t kFailedGapMs = 10000;
constexpr uint32_t kEraseGapMs = 10000;
constexpr uint32_t kHourMs = 60 * 60000;

}  // namespace

bool Saver::begin(laps::Flash& flash, uint32_t random, Kept* kept) {
    kept_ = kept;
    if (!store_.begin(flash, random)) return false;
    // One, so that this start can be written: the others in a quiet moment.
    if (!store_.room()) store_.eraseOne();
    return true;
}

void Saver::started(uint16_t start, Why ended) {
    if (!store_.ready()) return;
    start_ = start;
    Record last;
    Place at = 0;
    int got;
    do got = store_.before(&at, &last);
    while (got > 0 && last.kind != Kind::Mode && last.kind != Kind::Battery);
    if (got > 0) {   // else, or not read: how that one ended stays unknown
        const Mode mode = nowOf(last).mode;
        // Turned off, and then the power came: that is how long it was off.
        // After a restart it never was.
        const bool off = mode == Mode::Off && (ended == Why::PowerLost || ended == Why::None);
        if (mode != Mode::Unknown && !off) {
            const bool known = kept_->magic == kMagic && kept_->start == last.start && kept_->ms >= last.ms;
            Now n;
            n.why = ended;
            push(record(Kind::Mode, last.start, known ? kept_->ms : last.ms, n));
        }
    }
    kept_->magic = kMagic;
    kept_->start = start;
    kept_->ms = 0;
}

// False if there is no room for it.
bool Saver::push(const Record& r) {
    if (queued_ == kQueue) return false;
    queue_[queued_++] = r;
    return true;
}

void Saver::change(uint32_t ms, const Now& now) {
    mode_ = now.mode;
    if (now.battery.mv) batteryMs_ = ms;
    if (lost_) return;
    if (ms - hourMs_ >= kHourMs) hourMs_ = ms, changes_ = 0;
    if (++changes_ > kChangesAnHour || !push(record(Kind::Mode, start_, ms, now))) lost_ = true, lostMs_ = ms;
}

bool Saver::put(const Record& r) {
    const Store::Wrote w = store_.write(r);
    failed_ = w == Store::Wrote::Failed;
    if (w == Store::Wrote::Yes) dates_.wrote();
    return w == Store::Wrote::Yes;
}

// True if there was something to write, also when it could not be.
bool Saver::writeOne(uint32_t nowMs, const Now& now, laps::Clock& clock) {
    if (queued_) {
        if (!put(queue_[0])) return true;
        for (unsigned i = 1; i < queued_; ++i) queue_[i - 1] = queue_[i];
        --queued_;
        return true;
    }
    if (lost_ && nowMs - hourMs_ >= kHourMs) {
        // Not known since then, and what it is now.
        Now n;
        lost_ = false;
        hourMs_ = nowMs, changes_ = 0;
        push(record(Kind::Mode, start_, lostMs_, n));
        n.mode = mode_;
        n.battery = now.battery;
        push(record(Kind::Mode, start_, nowMs, n));
        return true;
    }
    Record r;
    if (dates_.due(nowMs, clock, &r)) {
        if (put(r)) dates_.saved(r);
        else dates_.askAgain();
        return true;
    }
    return false;
}

void Saver::tick(uint32_t nowMs, const Now& now, laps::Clock& clock, laps::Quiet::May may) {
    if (!store_.ready() || !start_) return;
    kept_->ms = nowMs;
    Now n = now;
    if (!begun_) {
        // The first from the start itself. A charger that does not answer
        // leaves the power unknown, but awake it is.
        if ((n.mode == Mode::Unknown || !n.battery.mv) && nowMs < kSettleMs) return;
        if (n.mode == Mode::Unknown) n.mode = Mode::Awake;
        if (n.mode == Mode::Awake) n.why = Why::Start;
        begun_ = true;
        change(0, n);
    } else if (flat_) {
        if (nowMs - flatMs_ < kFlatMs) return;
        flat_ = false;   // it is still here
        if (n.mode == Mode::Unknown) n.mode = Mode::Awake;
        n.why = n.mode == Mode::Cable ? n.why : Why::None;
        change(nowMs, n);
    } else if (n.mode != Mode::Unknown && n.mode != mode_) {
        if (n.mode == Mode::Awake && mode_ != Mode::Rest) n.why = mode_ == Mode::Cable ? Why::Unplugged : Why::None;
        change(nowMs, n);
    } else if (n.battery.mv && nowMs - batteryMs_ >= kBatteryEveryMs && !lost_) {
        batteryMs_ = nowMs;
        n.mode = mode_;
        push(record(Kind::Battery, start_, nowMs, n));   // no room: only a reading
    }
    if (failed_ && nowMs - failedMs_ < kFailedGapMs) return;
    failed_ = false;
    const bool wrote = writeOne(nowMs, n, clock);
    if (failed_) failedMs_ = nowMs;
    if (wrote && store_.room()) return;
    if (may == laps::Quiet::May::No || !store_.wantsErase(kAhead)) return;
    if (erased_ && nowMs - erasedMs_ < kEraseGapMs) return;
    erased_ = true;
    erasedMs_ = nowMs;
    store_.eraseOne();
}

void Saver::flat(uint32_t nowMs, const Battery& battery) {
    if (!store_.ready() || !start_ || flat_) return;
    flat_ = true;
    flatMs_ = nowMs;
    begun_ = true;
    mode_ = Mode::Off;
    Now n;
    n.mode = Mode::Off;
    n.why = Why::Flat;
    n.battery = battery;
    if (!queued_ && !lost_) put(record(Kind::Mode, start_, nowMs, n));
}

}  // namespace modes
