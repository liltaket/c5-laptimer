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
    struct Hump {
        uint64_t us;
        float top;
        bool quick;
        bool start = false;   // quick only for the way it left a stand
    };
    static constexpr unsigned kHeld = 6;
    static constexpr float kUnder = 8 * 64;

    // under: see above. follow false: the usual top stays once it is known.
    void setRules(float under, bool follow) { under_ = under, follow_ = follow; }
    // A round runs: the way past the gate of a drone that takes off near it
    // counts too (not for Manual's times). At the start signal it stands, for
    // all that is known.
    void inRound(bool on) {
        if (on != round_) stood_ = on, stand_ = level_;
        round_ = on;
    }
    // The passes' usual top is known: they count from the next one on.
    void know(float top) { settle(top), given_ = top; }
    // One reading in wire units. other: the strongest other seat now, whose
    // drone may be what is heard here. shape: takes the hump's points for a
    // better time, may be null. True: a hump ended with it, in *ended.
    bool sample(uint16_t wire, uint64_t tUs, uint16_t other, Shape* shape, Hump* ended);
    // A pass to report, if there is one: call it after each sample().
    bool next(Pass* out);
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
    // Learned, but nothing has counted for some laps while humps kept coming.
    bool lost(uint64_t nowUs) const;

private:
    static constexpr unsigned kPast = 6;
    // Widest first, for no gaps: there is one of these for each seat.
    uint64_t lastUs_ = 0;
    // The hump under way.
    uint64_t roseUs_ = 0, topUs_ = 0, belowUs_ = 0, easedUs_ = 0;
    uint64_t pastUs_ = 0;         // when past_[pastAt_] began
    uint64_t flatUs_ = 0;         // the last reading as high as the top
    uint64_t highUs_ = 0, overUs_ = 0;   // the last within kNearTop of it, and within kStoodFall
    // The passes so far.
    uint64_t passUs_ = 0;
    Hump humps_[kHeld] = {};   // held back, the oldest first
    // The readings within kNearTop of it: all told, the longest without one
    // farther down, the one now; and the time between them and since the last.
    uint32_t nearUs_ = 0, longestUs_ = 0, stayUs_ = 0, gapsUs_ = 0, awayUs_ = 0;
    float under_ = kUnder;
    float level_ = 0;    // up at once, down slowly: rides over the fades
    float low_ = 0;      // the lowest level since the last hump
    float usual_ = 0;
    float given_ = 0;    // the top from know(), 0 none
    float strong_ = 0;   // the top of one of the last two passes that was far over the usual one, else 0
    float lapUs_ = 0;    // the usual lap, 0 unknown
    uint16_t last_[2] = {};
    // Of the hump under way.
    uint16_t top_ = 0, other_ = 0;
    uint16_t stand_ = 0;          // the latest top while stood_
    uint16_t past_[kPast] = {};   // the highest reading of each kPastUs up to now
    uint16_t older_ = 0;          // the highest from before past_
    uint16_t before_ = 0, after_ = 0;   // the highest long before the top, and long after it
    uint8_t pastAt_ = 0;
    uint8_t count_ = 0, releasing_ = 0;   // of humps_
    bool ready_ = false;          // humps_[0] counts by itself
    bool strongLast_ = false;     // strong_ was the last pass
    bool follow_ = true;
    bool sampled_ = false, high_ = false, learned_ = false;
    bool round_ = false;          // see inRound()
    bool stood_ = false;          // the drone stands there, for all that is known: in a round only
    bool small_ = false;          // the hump under way rose by less than kRise

    void begin(uint64_t tUs, Shape* shape);
    void settle(float top);
    void hump(const Hump& h);
    void keep(const Hump& h);
    bool learn(bool again);   // true: found the passes among those held back
    void fill(const Hump& h);
    void counted(uint64_t us);
    bool due(const Hump& h) const;
};

}  // namespace detect
