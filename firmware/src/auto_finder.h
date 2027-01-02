// Finds one seat's passes from the shape of the signal (detect.h, Auto and
// Tuned). No ESP-IDF in here.
//
// - A hump is a rise of kRise over the lowest level since the last one, and
//   it ends once the level is kRise under its top. So the level itself does
//   not matter, nor the VTX's power, the gain or the noise.
// - A drone flies past the gate: a moment before and after the top the signal
//   is clearly lower (kQuick). One that is carried, or flies about farther
//   away, rises and falls slowly: it teaches the finder nothing. Before a lap
//   is known it is no pass either, unless as strong as the known top (kSure).
// - One that stands near the gate, on, and takes off there hardly rises on the
//   way. It flew past when its signal then soon falls a lot, but not all at
//   once as that of one that is turned off (kStoodFall). One that takes off
//   beside the gate and flies away from it looks the same, so this holds in a
//   round only.
// - The gate is where the drone comes closest, lap after lap. The first hump
//   can be anything, so it is held back until another as strong as it comes
//   (kAlike): then both are passes, handed over one after the other with the
//   times they happened. Nothing handed over is ever changed or taken back.
// - From then on a hump counts at once when its top is within `under` of the
//   usual one (within half of it when it comes sooner than a lap), and the
//   usual top follows the passes. A break of any length changes nothing.
// - A weaker one is held back too. When the next pass shows that it came just
//   when one was due, it was a pass, and is handed over before that.
// - When no hump has counted for some laps, but others keep coming, alike and
//   a lap apart, those are the passes now (another VTX power, a moved timer).
//   Far under a top that was given (kNear) it takes one more: a drone that
//   flies about farther away can look like that for a while.
//
// The numbers come from simulated flights (test/test_detect_modes.cpp), not
// from real ones.
#pragma once

#include <stdint.h>

#include "pass_shape.h"

namespace detect {

class AutoFinder {
public:
    struct Pass {
        uint64_t us;
        float top;
        bool held;   // held back: handed over after a later hump
    };
    // 8 bytes, for every seat keeps kHeld of them.
    struct Hump {
        uint64_t us : 48;     // 8.9 years
        uint64_t top : 14;    // wire units
        uint64_t quick : 1;
        uint64_t start : 1;   // quick only for the way it left a stand
    };
    static_assert(sizeof(Hump) == 8);
    static constexpr unsigned kHeld = 6;
    static constexpr uint16_t kUnder = 8 * 64;
    static constexpr uint32_t kDueStepUs = 2000;
    static constexpr uint32_t kGapUs = 10000000;   // longer than all that is timed in a hump

    // under: see above. follow false: the usual top stays once it is known.
    void setRules(uint16_t under, bool follow) { under_ = under, follow_ = follow; }
    // A round runs: the way past the gate of a drone that takes off near it
    // counts too (not for Manual's times). At the start signal it stands, for
    // all that is known.
    void inRound(bool on) {
        if (on != round_) stood_ = on, stand_ = level_;
        round_ = on;
    }
    // The passes' usual top is known: they count from the next one on.
    void know(uint16_t top) { settle(top), given_ = top; }
    // One reading in wire units, sinceUs after the one before, or kGapUs if
    // that was longer ago. other: the strongest other seat now, whose drone
    // may be what is heard here. shape: takes the hump's points, for its time.
    // True: a hump ended with it, in *ended.
    bool sample(uint16_t wire, uint64_t tUs, uint32_t sinceUs, uint16_t other, Shape& shape, Hump* ended);
    // A pass to report, if there is one: call it after each sample().
    bool next(Pass* out) { return (releasing_ || ready_) && take(out); }
    // Drops the hump under way; the signal starts anew.
    void stop();
    void reset() { *this = AutoFinder(); }

    bool rose() const { return high_; }   // a hump is under way
    // Whether the last hump stands out from what came before it.
    bool stoodOut() const { return top_ - before_ >= 4 * 64; }
    bool learned() const { return learned_; }
    float usualTop() const { return usual_; }     // while learned
    float lowestTop() const { return usual_ - under_; }   // a top that counts, while learned
    // Humps from sinceUs on held back that may still be handed over: not when
    // they have waited longer than any lap.
    unsigned held(uint64_t sinceUs, uint64_t nowUs) const;
    float heldTop(uint64_t nowUs) const;   // of the newest of them, NaN without
    // Learned, but nothing has counted for some laps while humps kept coming.
    bool lost(uint64_t nowUs) const;

private:
    static constexpr unsigned kPast = 6;
    // Widest first, for no gaps: there is one of these for each seat.
    uint64_t passUs_ = 0;      // the last pass
    Hump humps_[kHeld] = {};   // held back, the oldest first
    // The hump under way, on a clock of its own that stands still between
    // humps and after kGapUs of a hole: 32 bits never turn over in what is timed.
    uint32_t nowUs_ = 0;
    uint32_t roseUs_ = 0, topUs_ = 0;
    uint32_t belowUs_ = 0, easedUs_ = 0;   // while below_, eased_
    uint32_t pastUs_ = 0;         // when past_[pastAt_] began
    uint32_t flatUs_ = 0;         // the last reading as high as the top
    uint32_t highUs_ = 0, overUs_ = 0;   // the last within kNearTop of it, and within kStoodFall
    // The readings within kNearTop of it: all told, the longest without one
    // farther down, the one now; and the time between them and since the last.
    uint32_t nearUs_ = 0, longestUs_ = 0, stayUs_ = 0, gapsUs_ = 0, awayUs_ = 0;
    float level_ = 0;    // up at once, down slowly: rides over the fades
    float low_ = 0;      // the lowest level since the last hump
    float usual_ = 0;
    float lapUs_ = 0;    // the usual lap, 0 unknown; a longer one than kEven of it is left out
    // The lap after which a weak hump is due, and the last one that was far
    // longer, in kDueStepUs. lapUs_ stays short when the first two passes came
    // close together, this one does not. It is lapUs_ that says what came
    // early: a lap taken too long there would cost real passes.
    uint16_t due_ = 0, long_ = 0;
    uint16_t under_ = kUnder;
    uint16_t given_ = 0;    // the top from know(), 0 none
    uint16_t strong_ = 0;   // the top of one of the last two passes that was far over the usual one, else 0
    uint16_t last_[2] = {};
    // Of the hump under way.
    uint16_t top_ = 0, other_ = 0;   // other_: another seat's level at the top
    uint16_t from_ = 0, otherFrom_ = 0;   // the levels where the hump began
    uint16_t stand_ = 0;          // the latest top while stood_
    uint16_t past_[kPast] = {};   // the highest reading of each kPastUs up to now
    uint16_t older_ = 0;          // the highest from before past_
    uint16_t before_ = 0, after_ = 0;   // the highest long before the top, and long after it
    uint8_t pastAt_ = 0;
    bool below_ = false, eased_ = false;   // the level is kRise, kEased under the top
    uint8_t count_ = 0, releasing_ = 0;   // of humps_
    bool ready_ = false;          // humps_[0] counts by itself
    bool strongLast_ = false;     // strong_ was the last pass
    bool follow_ = true;
    bool sampled_ = false, high_ = false, learned_ = false;
    bool round_ = false;          // see inRound()
    bool stood_ = false;          // the drone stands there, for all that is known: in a round only
    bool small_ = false;          // the hump under way rose by less than kRise

    void begin(uint16_t x, uint16_t other, uint64_t tUs, Shape& shape);
    void settle(float top);
    void hump(const Hump& h);
    void keep(const Hump& h);
    bool learn(bool again);   // true: found the passes among those held back
    void fill(const Hump& h);
    void counted(uint64_t us);
    bool take(Pass* out);
    bool due(const Hump& h) const;
    float dueUs() const { return (float)(due_ * kDueStepUs); }
};

}  // namespace detect
