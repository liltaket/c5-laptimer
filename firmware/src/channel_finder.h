// Finds the channel of a drone that is held near the timer: measures every
// channel the receiver takes, over and over, between the scan's readings of
// the seats (timing.cpp), and names the strongest signal. It changes no seat:
// the page proposes the channel and the pilot decides. No ESP-IDF in here;
// the base station uses the View and its JSON.
//
// - A signal's frequency is the middle of its hump over the channels.
//   Channels nearer to it than kAlikeMhz cannot be told apart: the Raceband
//   one is proposed, else the nearest, and the others are named too.
// - Found: over the quiet channels by kHeardDb, over any other signal by
//   kClearDb, and in the same place for kSureUs. Close: another signal is
//   nearly as strong.
// - It goes on until it is stopped or kSearchUs have passed; what it found
//   last stays.
//
// The dB values and widths are guesses until a real transmitter was measured.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "channels.h"

namespace find {

constexpr uint64_t kSearchUs = 60000000;
constexpr uint64_t kSureUs = 1000000;
constexpr float kHeardDb = 15;
constexpr float kClearDb = 10;
constexpr float kEdgeDb = 6;      // a hump's edges are so far under its top
constexpr int kApartMhz = 30;     // nearer than this it is the same signal
// Digital video 27 MHz wide reads about 36 MHz wide. A hump wider than
// kWidestMhz is two signals on neighbouring channels.
constexpr int kWidestMhz = 52, kHalfMhz = 18;
constexpr int kSameMhz = 5;       // a signal that moves less has not moved
constexpr int kProposeMhz = 6;    // a Raceband channel this near goes first
constexpr int kAlikeMhz = 10;

constexpr unsigned kChannels = 45;   // those of channels.h that the receiver takes

// Those channels, the lowest first.
uint16_t channelAt(unsigned i);

enum class State : uint8_t { Off, Searching, Found, Close, None };
const char* stateName(State s);

struct Signal {
    uint16_t mhz = 0;   // the middle of what was heard, not a channel's
    uint8_t db = 0;     // over the quiet channels
};
struct View {
    uint8_t n = 0;      // which search since the start, from 1 (255 wraps to 1); 0 none yet
    State state = State::Off;
    uint8_t left = 0;   // seconds until it gives up, 0 when it is over
    uint8_t count = 0;
    Signal signals[2];  // the strongest first
};

// The channel to propose for a signal.
uint16_t channelFor(uint16_t mhz);
// [..]: the other channels that a signal there cannot be told from. Returns
// the length, 0 if it did not fit.
size_t alsoJson(uint16_t mhz, char* out, size_t cap);
// {"n":..,"state":..,"left":..,"signals":[{"mhz":..,"db":..,"also":[..]}]}: mhz is
// channelFor's, also the other channels within kAlikeMhz. Returns the length,
// 0 if it did not fit (never cut short).
size_t json(const View& v, char* out, size_t cap);
constexpr size_t kJsonCap = 256;   // always fits
// cmd=find&on=0|1: null, or why not (a fixed text, safe in JSON).
const char* fromForm(const char* form, bool* on);

class Finder {
public:
    void start(uint64_t nowUs);
    void stop();
    bool active() const { return active_; }
    // The next frequency to measure, and what was read there (dB). A failed
    // reading is left out: call next() again.
    uint16_t next();
    void push(uint16_t mhz, float db, uint64_t nowUs);
    // Also ends the search in time, when nothing can be read.
    const View& view(uint64_t nowUs);

private:
    struct Level {
        uint8_t reads = 0;
        float last[2] = {};
        float db = 0;   // the lowest of three readings, smoothed
    } levels_[kChannels];   // of the channels in rising order
    unsigned at_ = 0;
    bool active_ = false;
    uint64_t startUs_ = 0;
    uint16_t heardMhz_ = 0;    // the only strong signal, since sinceUs_; 0 none
    uint64_t sinceUs_ = 0;
    View view_;

    void judge(uint64_t nowUs);
    unsigned strongest(int awayFrom) const;
    float edgeOf(unsigned top, int step) const;
    uint16_t middleOf(unsigned top) const;
};

}  // namespace find
