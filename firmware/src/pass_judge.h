// Manual's passes, one seat's, before they are told (detect.h): a drone far
// from the gate, or on its way there, can take the signal just over the
// threshold. Told at once, that would be a pass, and the real one a moment
// later would come too soon after it to be a lap. So a pass much weaker than
// the seat's usual ones is held back until a stronger one can have come: of
// passes closer than most of a lap only the strongest is told. The others are
// told at once. Nothing told is ever changed or taken back.
// No ESP-IDF in here.
#pragma once

#include <stdint.h>

namespace detect {

class PassJudge {
public:
    struct Pass {
        uint64_t us;
        uint16_t top;   // wire units, 64 per dB
    };
    // A weak one waits so long, or four fifths of a lap.
    static constexpr uint64_t kHoldUs = 4000000;

    // A pass that is over. start: the level where one starts.
    void add(const Pass& p, int start) {
        const int usual = usualTop();
        const bool weak = p.top < (usual ? usual - kWeak : start + kBarely);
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
    static constexpr uint64_t kMoreUs = 2500000;   // longer than any pass waits for its time
    static constexpr uint32_t kSameMs = 1000;
    static constexpr unsigned kPast = 5;

    uint64_t untilUs_ = 0;     // held_ and weak: until then
    Pass pass_ = {}, out_ = {};
    uint32_t ms_[kPast] = {};  // the last ones told, the oldest first
    uint16_t top_[kPast] = {};
    uint8_t count_ = 0;
    bool held_ = false, weak_ = false, ready_ = false;   // ready_: out_ is told next

    bool tell(Pass* out) {
        *out = ready_ ? out_ : pass_;
        ready_ ? ready_ = false : held_ = false;
        const uint32_t ms = (uint32_t)(out->us / 1000);
        if (count_ && (int32_t)(ms - ms_[count_ - 1]) < (int32_t)kSameMs) {   // another top of the same pass
            if (out->top > top_[count_ - 1]) top_[count_ - 1] = out->top;
            return true;
        }
        // Two weak ones a lap apart: the passes are weaker now.
        const int usual = usualTop();
        const uint32_t lap = usualLapMs(usual);
        if (lap && out->top < usual - kWeak && top_[count_ - 1] < usual - kWeak && ms - ms_[count_ - 1] > lap / 10 * 7) drop(count_ - 1);
        if (count_ == kPast) drop(1);
        ms_[count_] = ms, top_[count_++] = out->top;
        return true;
    }
    void drop(unsigned n) {
        for (unsigned i = n; i < count_; ++i) ms_[i - n] = ms_[i], top_[i - n] = top_[i];
        count_ = (uint8_t)(count_ - n);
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
    // The middle one of the times between passes that were not weak, 0 without two of them.
    uint32_t usualLapMs(int usual) const {
        uint32_t laps[kPast], before = 0;
        unsigned n = 0;
        bool any = false;
        for (unsigned i = 0; i < count_; ++i) {
            if (top_[i] < usual - kWeak) continue;
            if (any) {
                unsigned at = n++;
                for (; at && laps[at - 1] > ms_[i] - before; --at) laps[at] = laps[at - 1];
                laps[at] = ms_[i] - before;
            }
            any = true, before = ms_[i];
        }
        return n ? laps[(n - 1) / 2] : 0;
    }
};

}  // namespace detect
