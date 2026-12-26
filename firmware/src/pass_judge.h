// Manual's passes, one seat's, before they are told (detect.h). Nothing told
// is ever changed or taken back, so two kinds are looked at first:
// - A drone far from the gate, or on its way there, can take the signal just
//   over the threshold. Told at once, that would be a pass, and the real one a
//   moment later would come too soon after it to be a lap. So a pass much
//   weaker than the seat's usual ones is held back until a stronger one can
//   have come: of passes closer than most of a lap only the strongest is told.
// - A drone that stays by the gate goes over the threshold many times. For one
//   whose signal is gone between its passes, those are no laps: the stay gives
//   one pass, and another when it ends in a pass through the gate.
// The others are told at once, some of them marked as doubtful.
// No ESP-IDF in here.
#pragma once

#include <stdint.h>

namespace detect {

class PassJudge {
public:
    // 8 bytes, for every seat keeps three of them.
    struct Pass {
        uint64_t us : 48;     // 8.9 years
        uint64_t top : 13;    // wire units, 64 per dB
        uint64_t fresh : 1;   // arrived() when it began
        uint64_t rose : 1;    // it stands out from what came before it
        uint64_t doubt : 1;   // told: perhaps no lap
    };
    // A weak one waits so long, or four fifths of a lap.
    static constexpr uint64_t kHoldUs = 4000000;
    // The signal gone for so long: the drone has left the gate.
    static constexpr uint64_t kAwayUs = 600000;

    // Each reading: whether the signal is up.
    void hears(bool up, uint64_t us) {
        if (!away_ && us - upUs_ >= kAwayUs) away_ = true, left(us);
        if (up) upUs_ = us;
    }
    // A pass begins. True: the drone had been away since the last one began.
    bool arrived() {
        const bool was = away_;
        away_ = false;
        return was;
    }
    // That pass is broken off: what is left of it is the one that begins.
    void brokenOff() { away_ = true; }
    // A race begins: the laps before it say nothing of those in it.
    void round() {
        if (count_ > 1) drop(count_ - 1);
        before_ = count_, stays_ = false;
    }
    // A pass that is over. start: the level where one starts.
    void add(const Pass& p, int start) {
        const int usual = usualTop();
        const bool weak = p.top < (usual ? usual - kWeak : start + kBarely);
        const uint32_t ms = (uint32_t)(p.us / 1000), sinceMs = ms - heardMs_;
        heardMs_ = ms;
        if (!p.fresh && goesAway()) {
            const uint32_t lapMs = usualLapMs(usual);
            // In a small room the signal is not always gone between two laps.
            if (lapMs >= kLongLapMs || sinceMs < part(lapMs, 70)) {
                if (held_) {
                    if (p.top > pass_.top) pass_.us = p.us, pass_.top = p.top, pass_.rose = p.rose, weak_ = weak;
                    return;
                }
                if (p.top < top_[count_ - 1] + kNearer) {
                    if (!stays_ || p.top >= stay_.top || p.us > stay_.us + kLatestUs) stay_ = p;
                    stays_ = true;
                    return;
                }
            }
        }
        if (held_ && p.us < untilUs_) {
            if (p.top <= pass_.top) return;
        } else {
            if (held_) ready_ = true, out_ = pass_;
            const uint64_t shareUs = (uint64_t)usualLapMs(usual) * 1000 / 5 * 4;
            untilUs_ = p.us + (shareUs && shareUs < kHoldUs ? shareUs : kHoldUs);
        }
        held_ = true, weak_ = weak, pass_ = p;
    }
    // The next one to tell, if there is one: call it after each reading, until
    // it says no. more: the signal is up, or a pass waits for its time.
    bool next(uint64_t nowUs, bool more, Pass* out) {
        if (!ready_ && (!held_ || (weak_ && nowUs < untilUs_ + (more ? kMoreUs : 0)))) return false;
        return tell(out);
    }
    // Likewise, but the seat is about to be changed: no other will come.
    bool last(Pass* out) { return (ready_ || held_) && tell(out); }
    // Whether one from sinceUs on is held back.
    bool holds(uint64_t sinceUs) const { return (held_ && pass_.us >= sinceUs) || (ready_ && out_.us >= sinceUs); }

private:
    static constexpr int kWeak = 4 * 64;      // this much under the usual top
    static constexpr int kBarely = 3 * 64;    // or, before there is one, no more over the start
    static constexpr int kNearer = 3 * 64;    // so much over the pass a stay gave: it was not the gate yet
    static constexpr uint64_t kMoreUs = 2500000;    // longer than any pass waits for its time
    static constexpr uint64_t kLatestUs = 2500000;  // a stay ends with the highest of its last ones
    static constexpr uint64_t kGoneUs = 3100000;    // from the gate until the drone is away
    static constexpr uint32_t kSameMs = 1000;
    static constexpr uint32_t kLongLapMs = 6000;
    static constexpr unsigned kPast = 5;

    uint64_t untilUs_ = 0;     // held_ and weak: until then
    uint64_t upUs_ = 0;        // the last reading with the signal up
    Pass pass_ = {}, out_ = {};
    Pass stay_ = {};           // stays_: the last pass of a drone that has not left since the one told
    uint32_t ms_[kPast] = {};  // the last ones told, the oldest first
    uint32_t heardMs_ = 0;     // the last one, told or not
    uint32_t sureMs_ = 0;      // the last one told without doubt
    uint16_t top_[kPast] = {};
    uint8_t fresh_ = 0;        // bit per one told
    uint8_t count_ = 0;
    uint8_t before_ = 0;       // 1: the oldest is from before the race
    bool held_ = false, weak_ = false, ready_ = false;   // ready_: out_ is told next
    bool away_ = true, stays_ = false;

    static uint32_t part(uint32_t ms, unsigned percent) { return ms / 100 * percent; }

    // The drone is away. If it left just after a pass taken for its stay, that
    // was one through the gate.
    void left(uint64_t nowUs) {
        if (stays_ && !held_ && !ready_ && stay_.top >= usualTop() - kWeak && nowUs < stay_.us + kGoneUs) held_ = true, weak_ = false, pass_ = stay_;
        stays_ = false;
    }
    bool tell(Pass* out) {
        *out = ready_ ? out_ : pass_;
        ready_ ? ready_ = false : held_ = false;
        const uint32_t ms = (uint32_t)(out->us / 1000);
        const int usual = usualTop();
        const uint32_t lap = usualLapMs(usual);
        const bool weak = out->top < usual - kWeak;
        // Much sooner than usual, once two laps say what that is, or no rise
        // from a drone that otherwise comes from far away.
        out->doubt = ms - sureMs_ < part(usualLapMs(usual, 2), weak ? 75 : 60) || (goesAway() && !out->rose);
        if (!out->doubt) sureMs_ = ms;
        if (count_ && (int32_t)(ms - ms_[count_ - 1]) < (int32_t)kSameMs) {   // another top of the same pass
            if (out->top > top_[count_ - 1]) top_[count_ - 1] = out->top;
            return true;
        }
        // Two weak ones a lap apart: the passes are weaker now.
        if (lap && weak && top_[count_ - 1] < usual - kWeak && ms - ms_[count_ - 1] > part(lap, 70)) drop(count_ - 1);
        if (count_ == kPast) drop(1);
        fresh_ = (uint8_t)((fresh_ & ((1u << count_) - 1)) | (unsigned)out->fresh << count_), ms_[count_] = ms, top_[count_++] = out->top;
        return true;
    }
    void drop(unsigned n) {
        for (unsigned i = n; i < count_; ++i) ms_[i - n] = ms_[i], top_[i - n] = top_[i];
        fresh_ = (uint8_t)(fresh_ >> n);
        count_ = (uint8_t)(count_ - n);
        before_ = 0;
    }
    // Whether the signal is usually gone between this seat's passes.
    bool goesAway() const {
        int more = 0;
        for (unsigned i = 1; i < count_; ++i) more += fresh_ >> i & 1 ? 1 : -1;
        return more >= 2;
    }
    // The second highest: neither one that came very near nor weak ones between the passes move it.
    int usualTop() const {
        int first = 0, second = 0;
        for (unsigned i = 0; i < count_; ++i) {
            if (top_[i] >= first) second = first, first = top_[i];
            else if (top_[i] > second) second = top_[i];
        }
        return count_ < 3 ? first : second;
    }
    // The middle one of the times between passes that were not weak, 0 without so many.
    uint32_t usualLapMs(int usual, unsigned least = 1) const {
        uint32_t laps[kPast], before = 0;
        unsigned n = 0;
        bool any = false;
        for (unsigned i = before_; i < count_; ++i) {
            if (top_[i] < usual - kWeak) continue;
            if (any) {
                unsigned at = n++;
                for (; at && laps[at - 1] > ms_[i] - before; --at) laps[at] = laps[at - 1];
                laps[at] = ms_[i] - before;
            }
            any = true, before = ms_[i];
        }
        return n >= least ? laps[(n - 1) / 2] : 0;
    }
};

}  // namespace detect
