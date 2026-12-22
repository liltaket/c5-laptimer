// Finds one seat's passes without any setting (detect.h, Mode::Auto), from
// the shape of the signal alone. No ESP-IDF in here.
//
// - A hump is a rise of kRise over the lowest level since the last one, and
//   it ends once the level is kRise under its top. So the level itself does
//   not matter, nor the VTX's power, the gain or the noise.
// - The gate is where the drone comes closest, lap after lap. The first hump
//   can be anything, so it is held back until another as strong as it comes
//   (kAlike): then both are passes, handed over one after the other with the
//   times they happened. Nothing handed over is ever changed or taken back.
// - From then on a hump counts at once when its top is within kUnder of the
//   usual one (within kUnderEarly when it comes sooner than a lap), and the
//   usual top follows the passes.
// - When no hump has counted for some laps, but others keep coming, those are
//   the passes now (another VTX power, a moved timer): learned as above.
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
    static constexpr unsigned kHeld = 6;

    // One reading in wire units. other: the strongest other seat now, whose
    // drone may be what is heard here. shape: takes the hump's points for a
    // better time, may be null.
    void sample(uint16_t wire, uint64_t tUs, float other, Shape* shape);
    // A pass to report, if there is one: call it after each sample().
    bool next(Pass* out);
    // Drops the hump under way; the signal starts anew.
    void stop();
    // Forgets everything.
    void reset() { *this = AutoFinder(); }

    bool learned() const { return learned_; }
    float usualTop() const { return usual_; }     // while learned
    float lowestTop() const;                      // a top that counts, while learned
    unsigned held() const { return releasing_ ? 0 : count_; }   // humps held back
    // Learned, but nothing has counted for some laps while humps kept coming.
    bool lost(uint64_t nowUs) const;

private:
    struct Hump {
        uint64_t us;
        float top;
    };
    bool sampled_ = false, high_ = false, learned_ = false;
    uint16_t last_[2] = {};
    uint64_t lastUs_ = 0;
    float level_ = 0;    // up at once, down slowly: rides over the fades
    float low_ = 0;      // the lowest level since the last hump
    // The hump under way.
    float top_ = 0, other_ = 0;
    uint64_t topUs_ = 0, belowUs_ = 0, easedUs_ = 0;
    // The passes so far.
    float usual_ = 0;
    float strong_ = 0;   // the last pass's top while far over the usual one, else 0
    uint64_t passUs_ = 0;
    float lapUs_ = 0;    // the usual lap, 0 unknown
    Hump humps_[kHeld] = {};   // held back, the oldest first
    uint8_t count_ = 0, releasing_ = 0;
    bool ready_ = false;       // humps_[0] counts by itself

    void hump(const Hump& h);
    void keep(const Hump& h);
    void learn();
    void counted(uint64_t us);
};

}  // namespace detect
