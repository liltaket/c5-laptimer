// The API calls about the timer: its link (/api/state, /api/cmd, /api/time),
// the others followed beside it (/api/timers, and timer=<id> with the first
// two: elsewhere that says which one must be in use),
// its update (/api/ota) and whose it is (/api/pair), and which of them wait
// for each other and for the simulator (sim_mode.h). No Arduino here:
// test/test_ota_link.cpp, test/test_pairs.cpp.
#pragma once

#include "crew.h"
#include "ota_update.h"
#include "pairs.h"

namespace base {

// A line over USB, "<METHOD> <path>[?query][ <body>]", taken apart in place.
// The form has the fields of both.
struct UsbRequest {
    const char *method, *path, *form;
    explicit UsbRequest(char* line);
    bool good() const { return path; }
};

// The lines that come over USB, a character at a time.
class UsbLines {
public:
    // The longest request there is: /api/splits with its 40 passes, 566.
    static constexpr size_t kMost = 639;
    enum class Got : uint8_t { More, Line, TooLong };
    // Line: line() has one, until the next character. TooLong: one has ended
    // that had no room, and nothing of it may be done.
    Got add(char c);
    char* line() { return text_; }

private:
    char text_[kMost + 1];
    size_t n_ = 0;
    bool tooLong_ = false;
};

struct Gate {
    Link& link;
    Updater& updater;
    Pairs& pairs;
    Crew& crew;
    // Often, before pairs.khz(): how the timer's update stands, and which
    // others are followed: none while something else has the radio. trial: as below.
    void follow(bool trial, uint32_t nowMs) {
        pairs.updating(updater.active(), updater.step() == Updater::Step::Done, nowMs);
        pairs.mayMove(!trial && !updater.active());
        crew.follow(!updater.active() && !updater.away(nowMs) && !pairs.active() && !pairs.forgetting(), nowMs);
    }
    // trial: this base station's own new firmware may still go back, or it
    // restarts into one: an older one knows nothing of a pair, and could not
    // reach the timer. sim: the
    // simulator is on, and has the receiver board: 503 for what needs the link.
    int api(const char* method, const char* path, const char* form, bool trial, bool sim, uint32_t nowMs, char* out, size_t cap, size_t* len);
    // A request with timer=<id> of another timer than the one in use: the
    // refusal is in out. What it asks for is never done to the one in use.
    bool otherTimer(const char* form, char* out, size_t cap, size_t* len) const;
    // Why the simulator may not have the board now, nor the base station
    // restart for it or for a new number (dongle_number.h), or null. ownUpdate: this
    // base station's own new firmware comes in, waits or is on trial.
    const char* simAgainst(bool ownUpdate, uint32_t nowMs) const;

private:
    int refuse(const char* why, char* out, size_t cap, size_t* len) const;
};

}  // namespace base
