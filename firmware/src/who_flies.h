// Who is here, for a practice without channels to set first: listens on every
// channel the receiver takes, between the scan's readings of the seats
// (timing.cpp), and keeps a list of the video transmitters it hears. It
// changes no seat and finds no pass. No ESP-IDF in here.
//
// - Video is always on the air and Wi-Fi is not: a signal is one that is there
//   in all of a second's readings, kSureLooks seconds in a row.
// - Side by side: a hump over the channels is one transmitter, or as many as
//   its width has room for. A weaker one shows only as a hump of its own, not
//   as a slope of a stronger one's.
// - Heard stays on the list until it was silent for kGoneUs: a drone on the
//   far side of its course, or behind a tree, has not gone. Only the time it
//   listens counts: during a race or at rest nobody falls silent.
// - Somebody on the list who is strong now and then keeps the timer awake, on
//   any channel (near). One who is always weak does not: others that fly far
//   off do not empty the battery.
// - At rest each look (rest.h) reads some channels too, so that all have been
//   read in kGlanceUs. One that is strong is read on and on: Wi-Fi lets go
//   within kStayUs, video does not and wakes the timer.
//
// The dB values and widths are guesses until a real transmitter was measured.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "channel_finder.h"

namespace who {

constexpr uint64_t kLookUs = 1000000;
constexpr unsigned kLeastReads = 12;   // of each channel in a look, else it goes on
constexpr uint8_t kSureLooks = 3;
constexpr uint64_t kGoneUs = 90000000;
constexpr float kNewDb = 10;       // over the quiet channels, to be put on the list
constexpr float kSteadyDb = 6;     // over them in all readings, or all but one of a signal under kStrongDb
constexpr float kStrongDb = 16;
constexpr float kStillDb = 6;      // over them, to be heard again
constexpr uint64_t kPauseUs = 500000;   // longer between two readings: it did not listen
constexpr float kHiddenDb = 25;    // so much weaker than another within kNearMhz it may be only that one's
constexpr int kNearMhz = 100;
constexpr uint8_t kNearDb = 16;    // over them, to keep the timer awake
constexpr float kWakeDb = kNearDb + 2;   // over them, to wake it
constexpr uint64_t kGlanceUs = 4000000, kStayUs = 60000;
constexpr unsigned kStayLow = 8;   // so many readings under kSteadyDb: it let go
constexpr unsigned kMost = 9;      // one more than the seats: the page can say that there is no room

// The list as the page and a base station get it.
struct View {
    bool works = false;    // false: no Watch, nothing listens
    bool on = false;
    uint8_t changes = 0;   // goes on by one when somebody comes or goes
    uint8_t count = 0;
    struct Item {
        uint16_t mhz = 0;
        uint8_t db = 0, ago = 0;   // seconds since it was heard, to 255
        uint32_t sinceMs = 0;      // when it came, on the timer's clock as the passes: those from before are not its
    } items[kMost];
};
// `air` in /api/state is {"on":..,"heard":[..]}, in the order they came, each
// {"mhz":..,"db":..,"ago":..,"since":..,"also":[..]}: mhz and also as in
// find::json. Returns one's length, 0 if it did not fit (never cut short).
size_t json(const View::Item& h, char* out, size_t cap);
constexpr size_t kJsonCap = 96;   // always fits

class Watch {
public:
    void start(uint64_t nowUs);
    void stop();
    bool on() const { return on_; }
    // The next frequency to measure, and what was read there (dB).
    uint16_t next() const;
    void push(uint16_t mhz, float db, uint64_t nowUs);
    // Since the last call: somebody on the list was kNearDb strong.
    bool near() {
        const bool was = near_;
        near_ = false;
        return was;
    }
    // At rest, instead of next() and push(): so many readings in each look.
    static constexpr unsigned glances(unsigned looksPerS) {
        return (unsigned)((find::kChannels * 1000000ull + kGlanceUs * looksPerS - 1) / (kGlanceUs * looksPerS));
    }
    uint16_t glanceAt() const { return find::channelAt(glanceAt_); }
    // db: NAN if it could not be read. Again: the same channel at once, that
    // is no reading of its own. Here: somebody is.
    enum class Glance : uint8_t { No, Again, Here };
    Glance glance(float db, uint64_t nowUs);
    View view(uint64_t nowUs) const;

private:
    struct Heard {
        uint16_t mhz = 0;      // the middle of what was heard, not a channel's: find::channelFor
        uint8_t db = 0;        // over the quiet channels, when last heard
        uint8_t looks = 0;     // in a row, to kSureLooks: then it is on the list
        uint64_t lastUs = 0, sinceUs = 0;
        uint64_t pausedUs = 0;   // pausedUs_ when it was last heard
    };
    struct Level {
        float sum = 0, low = 0, low2 = 0;   // of this look: all, the lowest, the one after it
    } levels_[find::kChannels];
    float mean_[find::kChannels];           // of the look just over; at rest the last reading
    Heard heard_[kMost];
    unsigned count_ = 0, at_ = 0, sweeps_ = 0;
    uint64_t sinceUs_ = 0, readUs_ = 0;   // this look's start, the last reading
    uint64_t pausedUs_ = 0;               // not listened, all told
    uint64_t stayUs_ = 0;                 // a glance goes on since then, 0: none does
    unsigned glanceAt_ = 0, low_ = 0;
    float letGoDb_ = 0;
    bool on_ = false, near_ = false, known_ = false;   // known_: mean_ is, of all channels
    uint8_t changes_ = 0;

    float quiet() const;
    void look(uint64_t nowUs);
    void heard(uint16_t mhz, uint8_t db, uint64_t nowUs);
};

}  // namespace who
