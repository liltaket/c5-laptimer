// Split times and speeds on a course: the lap timer and other timers in the
// order they are flown past. From each to the next is a stretch, and the last
// one goes back to the lap timer. A stretch whose length is known also gives
// the average speed over it.
//
// The rules:
//   - The lap timer alone makes laps, as the page does (Rules).
//   - Exactly one pass at another timer inside a lap counts. None, or more
//     than one, and the lap has no time there: it is never guessed.
//   - Until that timer is known to have told all it saw, a missing pass is
//     waited for.
//   - A lap or a pass whose channel is not known may be anybody's: neither
//     "none" nor a time is said then.
//   - A pass that comes late, or again with another time, corrects the laps.
//
// Passes and what a timer has told come in through passed() and heard(), on
// the lap timer's clock: how they came here is not known in here. Neither are
// people: a lap is on a seat.
//
// No Arduino or ESP-IDF here: test/test_splits.cpp. One task at a time.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

namespace course {

constexpr unsigned kTimers = 5;      // on a course, the lap timer too
constexpr unsigned kSeats = 8;
constexpr unsigned kPasses = 256;    // of all timers; what falls out leaves its laps as they are
constexpr unsigned kLaps = 160;      // with the passes 11.6 kB, taken only while there is a course
constexpr size_t kName = 20;
constexpr uint32_t kLongest = 50000;   // decimetres

struct Course {
    struct Timer {
        uint32_t id = 0;             // its pair's (pairs.h); 0: a lap timer without one
        uint32_t dm = 0;             // to the next one, decimetres; 0: not known
        char name[kName + 1] = "";   // of the place
    };
    unsigned n = 0;   // 0: no course, else 2 to kTimers. The first is the lap timer
    Timer timers[kTimers];
    bool valid() const;
    bool sameTimers(const Course& o) const;
};

struct Pass {
    uint32_t timer = 0;   // as in the course
    uint16_t id = 0;      // its own for each in one start of the timer; the same again replaces it
    uint16_t boot = 0;    // which start: the timer counts from 1 again after the next. Told apart by its last 10 bits
    uint32_t ms = 0;
    uint16_t offCm = 0;   // how far from the timer the drone may have been then, in 95 of 100; 0: not known,
                          // also when the two clocks are not known to 5 ms
    uint16_t mhz = 0;     // who it was: the timers' seats need not be the same. 0: not known
    uint8_t seat = 0;     // the lap timer's
    bool either = false;  // without a channel: the one told before does not hold. Else that is kept
};

// What makes a lap out of the lap timer's passes: the page's own rules.
class Rules {
public:
    struct Part {              // practice, or a round
        uint32_t no = 0;       // no lap goes from one part to another
        uint32_t fromMs = 0;
        bool signal = false;   // the first lap goes from fromMs, the start signal
        uint32_t minLapMs = 0, maxLapMs = 0;   // a pass sooner is none, one later begins anew; 0: no such limit
    };
    virtual ~Rules() = default;
    virtual Part at(uint32_t ms) const = 0;
    virtual bool out(const Pass& p) const = 0;   // of the lap timer's, taken out by hand
};

// When a time or a speed is good enough to be told. What a stretch is off by is
// a distance, whatever the speed and the length: so many per cent of the
// length are so many of the speed. From simulated flights past two timers, the
// real detector on both; no real flight has been compared.
constexpr uint32_t kApartMs = 2000;     // without a length: flown faster, both timers may have seen the same moment
constexpr uint32_t kFastest = 7000;     // cm/s, with one: faster is a mistake
constexpr unsigned kTellPct = 10;       // off by no more: a speed
constexpr unsigned kBoardPct = 5;       // and one that can be a best: the best of many picks out the errors
constexpr unsigned kAgainPct = 10;      // so much over the next best, it waits for another like it

enum class Why : uint8_t { Ok, Flying, Waiting, None, Several, Order, Start, Unknown };

struct Leg {
    Why why = Why::Flying;
    uint32_t ms = 0;
    bool sure = false;
    bool speed = false;        // the length is known
    uint32_t cmps = 0, offCmps = 0;   // cm/s; offCmps 0: not known
    bool speedSure = false;
    bool board = false;        // good enough for a best
};

struct Lap {
    uint32_t n = 0;            // of its last change
    uint32_t startMs = 0, endMs = 0;
    uint32_t atMs[kTimers - 1] = {};   // where at[] is Ok
    uint16_t from = 0, to = 0;   // the lap timer's pass ids
    uint16_t offCm[kTimers + 1] = {};  // of the start, each other timer and the end
    uint16_t mhz = 0;
    Why at[kTimers - 1] = {};
    uint8_t seat : 3;
    bool signal : 1;           // from the start signal: no pass from
    bool open : 1;             // being flown: no end, no pass to
    bool settled : 1;          // every timer has told all of it
    bool gone : 1;             // was no lap after all
    bool seen : 1;             // Splits::work()'s
    Lap() : seat(0), signal(false), open(false), settled(false), gone(false), seen(false) {}
};
static_assert(sizeof(Lap) == 52 && kSeats == 8, "kLaps of them are held");

struct Best {
    bool have = false, haveSpeed = false;
    uint32_t ms = 0, msStart = 0, cmps = 0, cmpsStart = 0;   // of the laps that start so
};

// Where a course's passes and laps are held: taken when there is a course, and
// given back when there is none. take(): null if there is no room.
class Memory {
public:
    virtual ~Memory() = default;
    virtual void* take(size_t n) { return malloc(n); }
    virtual void give(void* p) { free(p); }
};

class Splits {
public:
    Splits(const Rules& rules, Memory& memory) : rules_(rules), memory_(memory) {}
    ~Splits() { release(); }
    Splits(const Splits&) = delete;
    Splits& operator=(const Splits&) = delete;

    const Course& course() const { return course_; }
    // A valid one. fresh() too if the timers or their order are others. False:
    // no memory for it, and the one before stays.
    bool set(const Course& c);
    // The memory for a course, before there is one: a set() after it takes it,
    // or gives it back.
    bool reserve();
    // The lap timer has started again, or its passes come anew: all is
    // forgotten. Another number of starts(): every timer's passes are wanted
    // from the beginning.
    void fresh();
    uint32_t starts() const { return starts_; }
    void passed(const Pass& p);
    // Everything that timer saw before ms has been told with passed().
    void heard(uint32_t timer, uint32_t ms);
    bool heardUpTo(unsigned timer, uint32_t* ms) const { return *ms = heardMs_[timer], heard_[timer]; }
    void rulesChanged() { due_ = true; }
    // Makes the laps, if anything has come. Before anything below is asked.
    void work();

    uint32_t changes() const { return n_; }
    // The lap changed first after n, or null.
    const Lap* after(uint32_t n) const;
    Leg leg(const Lap& lap, unsigned stretch) const;
    // Of the laps that are over and settled and that mine() says yes to. A
    // speed far over the next one is left out until there is another like it.
    Best best(unsigned stretch, bool (*mine)(void* me, const Lap& lap), void* me) const;
    uint32_t tooLate() const { return tooLate_; }   // passes from before all that is held

private:
    struct Held {   // a Pass
        uint32_t ms;
        uint16_t id, offCm, mhz;
        uint16_t boot : 10, place : 3, seat : 3;   // place: its timer's on the course
        bool of(unsigned at, const Pass& p) const { return place == at && id == p.id && boot == p.boot % 1024; }
    };
    static_assert(sizeof(Held) == 12 && kTimers <= 8 && kSeats <= 8);
    struct Chain {   // a seat's last pass that counted
        bool on = false;
        uint32_t part = 0;
        Held last = {};
    };
    struct All {
        Held passes[kPasses];     // by time
        Chain before[kSeats];     // as far as the passes that have fallen out go
        Lap laps[kLaps];
    };
    enum class Makes : uint8_t { Nothing, Lap, SignalLap };
    static Makes step(Chain& c, const Held& p, const Rules::Part& part);
    void release();
    bool out(const Held& p) const;
    int placeOf(uint32_t timer) const;
    void seat(unsigned s);
    void lap(const Held* from, uint32_t startMs, const Held* to, unsigned seat, uint16_t mhz);
    void keep(Lap& lap);
    void dropOldest();

    const Rules& rules_;
    Memory& memory_;
    Course course_;
    All* all_ = nullptr;       // while there is a course
    unsigned held_ = 0;        // passes
    bool haveFloor_ = false;
    uint32_t floorMs_ = 0;     // of the last one that did: laps from there or earlier stay as they are, if they are over
    bool heard_[kTimers] = {};
    uint32_t heardMs_[kTimers] = {};
    bool haveLatest_ = false;
    uint32_t latestMs_ = 0;    // the lap timer's clock got at least this far
    bool due_ = false;
    unsigned count_ = 0;       // laps
    uint32_t n_ = 0;
    uint32_t starts_ = 0;
    uint32_t tooLate_ = 0;
};

}  // namespace course
