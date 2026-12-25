// The course (splits.h) for the pages: its API, where it is kept, and the lap
// timer's part of it, from the link, and the other timers' from theirs
// (crew.h), told on the lap timer's clock.
//
//   Every answer of the API has the header X-Splits: tag() while there is a
//   course. Another one than a page has: ask for the splits.
//   GET  /api/course {"ok","rev","max","timers":[{"id","name","m","heard"}]}
//        The lap timer first, then the others as they are flown past. id: as in
//        /api/pair, null for a lap timer without a pair. m: metres to the
//        next one, the last one's to the lap timer; null: not known. heard:
//        all it saw before this moment has come, on the lap timer's clock, or
//        null. No course: no timers. "no_room":true too: one is stored, and
//        there was no memory for it when the base station started.
//   POST /api/course n=0-5&id0=&name0=&m0=&id1=... all of it, n=0 for none.
//        Metres 1 to 5000, one decimal at most.
//   GET  /api/splits?since=N
//        {"ok","run","boot","timer_id","course","next","more","laps":[...],"best":[...]}
//        The laps changed after N. {"n","seat","mhz","start","end","from","to",
//        "legs":[one a stretch]}: known by seat and start, the same again
//        replaces it; "gone":true instead of the rest: it was none. end and to
//        null: being flown. from null: from the start signal. from and to:
//        ids of passes in /api/state.
//        A leg: {"ms","sure"} and with a length {"mps","mps_err" (null: not
//        known),"mps_sure","mps_board" (good enough for a best)},
//        or {"why"}: flying, waiting (that timer has not told yet), none,
//        several, order (not flown past in the course's), start (from the
//        start signal), unknown (the channel then is not known, mhz is 0, or
//        that of a pass at that timer: it may still come). Not sure: not good enough to be told.
//        best: a seat's shortest and fastest of the laps held, with the start
//        of the lap it is from. Whose lap it was the page knows.
//        run, boot and timer_id as in /api/state, course: rev. Another one: ask from 0.
//        more: there are more, after next.
//   POST /api/splits boot=&out=<seat>:<ms>,...: these passes of the lap
//        timer are none, all of them each time.
//
// A lap is what it is on the page (web/index.html): in a round by the round's
// rules, else by the shortest and longest lap given to follow().
// No Arduino here: test/test_course.cpp.
#pragma once

#include "base_link.h"
#include "splits.h"

namespace course {

constexpr unsigned kOut = 40;            // passes taken out by hand
constexpr size_t kText = 2 + 3 + kTimers * (13 + 7 + kName + 11) + 1;   // text()
constexpr uint32_t kFollowMs = 100;      // how often the laps are made
constexpr size_t kTag = 22;

// How far from the timer a drone may be at the time of its pass, in cm, by how
// passes are found (Pass::offCm). peak and threshold in LapRF units.
uint16_t offCm(const detect::Common& how, uint16_t peak, uint16_t threshold);

class Board : private Rules {
public:
    // Stores the course, as one text of JSON: null, or why not. And has the
    // memory for its passes and laps.
    class Keep : public Memory {
    public:
        virtual const char* save(const char* text) = 0;   // "": there is none
    };
    explicit Board(Keep& keep) : splits_(*this, keep), keep_(keep) {}

    // What save() was given; false, and no course, if it is not that or there
    // is no memory for it, which GET /api/course says then.
    bool restore(const char* text, size_t n);
    // The lap timer's new passes, and what a lap is outside a round. timer: its
    // pair's id, 0 without one.
    void follow(const base::Link& link, uint32_t timer, uint32_t minLapMs, uint32_t maxLapMs, uint32_t nowMs);
    // The same of another timer on the course, by its own link. After follow().
    void followOther(const base::Link& link, uint32_t timer, uint32_t nowMs);
    bool noRoom() const { return noRoom_; }
    Splits& splits() { return splits_; }
    // False: no course.
    bool tag(char out[kTag]) const;
    // Another number when tag() is another one, or gone.
    uint32_t news() const { return splits_.course().n ? lap_.run + splits_.changes() + 1 : 0; }
    // One request. JSON in out, the HTTP status back.
    int api(const char* method, const char* path, const char* form, char* out, size_t cap, size_t* len);

private:
    Part at(uint32_t ms) const override;
    bool out(const Pass& p) const override;
    static const char* read(const char* form, Course* to);
    static void write(const Course& c, char out[kText]);
    const char* change(const char* form);
    const char* takeOut(const char* form);
    uint32_t rulesSum() const;

    Splits splits_;
    Keep& keep_;
    uint32_t rev_ = 1;
    bool noRoom_ = false;    // restore() found no memory for the course that is stored
    const base::Link* link_ = nullptr;   // from the first follow()
    uint32_t minLapMs_ = 0, maxLapMs_ = 0;
    // The passes of one timer, as far as they are told.
    struct Told {
        uint32_t run = 0, next = 1, starts = 0, timer = 0;
        uint32_t again = 0;     // from this pass on the detection was not known: they are told again. 0: none
        uint32_t how = 0;       // how passes are found, 0 not known yet
        uint32_t howFrom = 1;   // the first pass sure to be found that way
        uint32_t channels = 0;  // link.channelsFound(), when the passes were told
        uint32_t ms = 0;
        bool followed = false;  // at ms
    };
    // timeMs: from that timer's clock to the lap timer's.
    void tell(Told& t, const base::Link& link, uint32_t timeMs, uint32_t nowMs);
    Told lap_, others_[kTimers - 1];
    uint16_t boot_ = 0;
    uint32_t sum_ = 0;       // of the rules the laps were made by
    struct Out {
        uint32_t ms;
        uint8_t seat;
    } out_[kOut] = {};
    unsigned outs_ = 0;
};

}  // namespace course
