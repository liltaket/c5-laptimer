// The timer's own race session (race.cpp): rounds that everyone flies at once,
// one seat each, under a format the page sets. The rules here, without
// ESP-IDF, so the PC tests (test/test_race.cpp) run this exact code; the
// page ranks the rounds by the same rules (web/index.html).
//
// A round ends by itself:
// - EndBy::Laps (and every final): once each pilot in it has flown the laps,
//   or `mins` after the start, whichever is first.
// - EndBy::Time: `mins` after the start, each pilot's next pass then finishes
//   their lap; the round ends once all have, or kGraceMs after the time.
// A pilot is in the round from their first counted pass. With a holeshot
// that first pass only starts their clock; without, their first lap runs
// from the start. While the finder holds passes back that may make another
// pilot one of the round (hold()), it does not end by its laps. A pass sooner
// than the minimum lap after the pilot's last counted one (or after the
// start) is not counted, nor one before the start.
//
// With auto-start on, the next round is staged `autoS` after a round ends
// (not after a final).
// The session keeps the last kRounds rounds, each with its own rules, until
// it is cleared; the passes themselves are kept by the caller.
#pragma once

#include <stdint.h>

namespace racelogic {

constexpr unsigned kSeats = 8;
constexpr unsigned kRounds = 32;
constexpr uint32_t kGraceMs = 30000;   // a timed round's last lap
// A round at its limit waits so long for passes that are held back: longer than
// Manual holds one (pass_judge.h).
constexpr uint32_t kHeldMs = 7000;
constexpr uint32_t kMaxDelayMs = 60000;   // what a base station sends at most

enum class EndBy : uint8_t { Laps = 0, Time = 1 };
// How the page ranks the qualifying rounds; the timer only keeps it.
enum class Rank : uint8_t { Laps = 0, Best = 1, Best3Consecutive = 2, Best3 = 3 };

struct Format {
    EndBy endBy = EndBy::Laps;
    uint8_t laps = 3;          // 1-50
    uint8_t mins = 2;          // 1-30: a timed round's time, else its limit
    bool holeshot = true;
    uint16_t autoS = 0;        // 0 off, or 10-900 s between rounds
    uint8_t delayMinS = 2, delayMaxS = 5;   // 0-30: the random start delay
    uint16_t minLapDs = 30;    // 0-600 tenths of a second
    Rank rank = Rank::Laps;
};
inline bool valid(const Format& f) {
    return (f.endBy == EndBy::Laps || f.endBy == EndBy::Time) && f.laps >= 1 && f.laps <= 50 && f.mins >= 1 &&
           f.mins <= 30 && (f.autoS == 0 || (f.autoS >= 10 && f.autoS <= 900)) && f.delayMaxS <= 30 &&
           f.delayMinS <= f.delayMaxS && f.minLapDs <= 600 && (uint8_t)f.rank <= (uint8_t)Rank::Best3;
}

inline bool operator==(const Format& a, const Format& b) {
    return a.endBy == b.endBy && a.laps == b.laps && a.mins == b.mins && a.holeshot == b.holeshot &&
           a.autoS == b.autoS && a.delayMinS == b.delayMinS && a.delayMaxS == b.delayMaxS &&
           a.minLapDs == b.minLapDs && a.rank == b.rank;
}

// The format's random start delay, from a random number.
inline uint32_t delayFor(const Format& f, uint32_t randomMs) {
    uint32_t span = (f.delayMaxS - f.delayMinS) * 1000u;
    return f.delayMinS * 1000u + (span ? randomMs % (span + 1) : 0);
}

// A round and the rules it ran under. endMs 0 while it runs.
struct Round {
    uint16_t n = 0;
    bool final = false;
    EndBy endBy = EndBy::Laps;
    uint8_t laps = 0, mins = 0;
    bool holeshot = false;
    uint16_t minLapDs = 0;
    uint32_t startMs = 0, endMs = 0;
};

enum class State : uint8_t {
    Idle,       // no round, no auto-start
    Staging,    // a round starts at startMs
    Running,    // a round runs
    Finishing,  // a timed round's time is up: the last laps
    Waiting,    // auto-start: the next round is staged at nextMs
};
// What a step did, for the caller's lights and logs.
enum Event : uint8_t { kNone = 0, kStarted = 1, kEnded = 2, kStaged = 4 };

class Session {
public:
    State state() const { return state_; }
    const Format& format() const { return format_; }
    // Refused while a round is staged or runs.
    bool setFormat(const Format& f) {
        if (!valid(f) || busy()) return false;
        if (!(format_ == f)) ++changes_;
        format_ = f;
        if (state_ == State::Waiting && !f.autoS) state_ = State::Idle;
        else if (state_ == State::Waiting) nextMs_ = lastEnd_ + f.autoS * 1000u;
        return true;
    }
    // Stages the next round delayMs from now (Idle or Waiting). A final is
    // first to finalLaps laps (1-50).
    bool start(uint32_t nowMs, uint32_t delayMs, bool final = false, uint8_t finalLaps = 0) {
        if (busy() || delayMs > kMaxDelayMs || (final && (finalLaps < 1 || finalLaps > 50))) return false;
        Round r;
        r.n = (uint16_t)(nextN_++);
        r.final = final;
        r.endBy = final ? EndBy::Laps : format_.endBy;
        r.laps = final ? finalLaps : format_.laps;
        r.mins = format_.mins;
        r.holeshot = format_.holeshot;
        r.minLapDs = format_.minLapDs;
        r.startMs = nowMs + delayMs;
        if (count_ == kRounds) {   // the oldest goes
            for (unsigned i = 1; i < kRounds; ++i) rounds_[i - 1] = rounds_[i];
            --count_;
        }
        rounds_[count_++] = r;
        for (unsigned i = 0; i < kSeats; ++i) seats_[i] = SeatRun{};
        state_ = State::Staging;
        ++changes_;
        return true;
    }
    // Whether a round is staged or runs that does not start at startMs.
    bool anotherRound(uint32_t startMs) const { return busy() && current()->startMs != startMs; }
    // Ends the round now, or calls off one not started yet; stops auto-start.
    void stop(uint32_t nowMs) {
        if (state_ == State::Staging) {
            --count_;
            --nextN_;
        } else if (state_ == State::Running || state_ == State::Finishing) {
            end(nowMs);
        }
        state_ = State::Idle;
        ++changes_;
    }
    // Forgets the rounds (not while one is staged or runs).
    bool clear() {
        if (busy()) return false;
        count_ = 0;
        nextN_ = 1;
        state_ = State::Idle;
        ++id_;
        ++changes_;
        return true;
    }
    // A counted pass on the timer's clock. Returns kEnded if it ended the round.
    uint8_t pass(unsigned seat, uint32_t ms) {
        if (seat >= kSeats || (state_ != State::Running && state_ != State::Finishing)) return kNone;
        const Round& r = rounds_[count_ - 1];
        if ((int32_t)(ms - r.startMs) < 0 || (int32_t)(ms - limitOf(r)) >= 0) return kNone;
        SeatRun& s = seats_[seat];
        if (s.done) return kNone;
        uint32_t from = s.in ? s.lastMs : r.startMs;
        bool clockOnly = !s.in && r.holeshot;
        if (!clockOnly && ms - from < r.minLapDs * 100u) return kNone;
        s.in = true;
        s.lastMs = ms;
        if (!clockOnly) ++s.laps;
        // A pass is reported a little after its time: its own time decides.
        if (r.endBy == EndBy::Laps ? s.laps >= r.laps : (int32_t)(ms - (r.startMs + r.mins * 60000u)) >= 0)
            s.done = true;
        return endIfDone();
    }
    // The seats (bit per seat) with passes from this round's time held back.
    // Returns kEnded if the round waited only for them.
    uint8_t hold(uint8_t seats) {
        held_ = seats;
        return state_ == State::Running || state_ == State::Finishing ? endIfDone() : (uint8_t)kNone;
    }
    // Moves the session on; call it often (every 100 ms is plenty). randomMs
    // is a fresh random number, for an auto-started round's delay. blocked:
    // another race (a LapRF client's) runs, so auto-start stops, a staged
    // round is called off and one that runs ends as stop() does, with the
    // laps flown and without kEnded: the lights are the other race's.
    uint8_t step(uint32_t nowMs, uint32_t randomMs, bool blocked) {
        if (blocked && busy()) {
            stop(nowMs);
            return kNone;
        }
        switch (state_) {
        case State::Staging:
            if ((int32_t)(nowMs - rounds_[count_ - 1].startMs) < 0) return kNone;
            state_ = State::Running;
            ++changes_;
            return kStarted;
        case State::Running:
        case State::Finishing: {
            const Round& r = rounds_[count_ - 1];
            uint32_t timeUp = r.startMs + r.mins * 60000u;
            if ((int32_t)(nowMs - timeUp) < 0) return kNone;
            if (r.endBy == EndBy::Time && state_ == State::Running) {
                state_ = State::Finishing;
                ++changes_;
                return kNone;
            }
            const uint32_t endMs = limitOf(r);
            if ((int32_t)(nowMs - endMs) < (held_ ? (int32_t)kHeldMs : 0)) return kNone;
            end(endMs);   // at its time, however late this step
            return kEnded;
        }
        case State::Waiting: {
            if ((int32_t)(nowMs - nextMs_) < 0) return kNone;
            if (blocked) {
                state_ = State::Idle;
                ++changes_;
                return kNone;
            }
            return start(nowMs, delayFor(format_, randomMs)) ? kStaged : kNone;
        }
        default:
            return kNone;
        }
    }

    unsigned roundCount() const { return count_; }
    const Round& round(unsigned i) const { return rounds_[i]; }   // 0 the oldest kept
    const Round* current() const { return count_ ? &rounds_[count_ - 1] : nullptr; }
    uint32_t nextMs() const { return state_ == State::Waiting ? nextMs_ : 0; }
    // A new number for each clear(): rounds are numbered from 1 again.
    uint8_t id() const { return id_; }
    // Counts every change to the rounds, the state or the format's use.
    uint32_t changes() const { return changes_; }
    // A round is staged or runs.
    bool busy() const { return state_ == State::Staging || state_ == State::Running || state_ == State::Finishing; }
    unsigned laps(unsigned seat) const { return seat < kSeats ? seats_[seat].laps : 0; }

private:
    struct SeatRun {
        bool in = false, done = false;
        uint16_t laps = 0;
        uint32_t lastMs = 0;
    };
    // When it ends, whoever still flies.
    static uint32_t limitOf(const Round& r) {
        return r.startMs + r.mins * 60000u + (r.endBy == EndBy::Time ? kGraceMs : 0);
    }
    uint8_t endIfDone() {
        // The latest finish, not the last one reported: a slow pass is
        // reported after a quicker one that finished later.
        const SeatRun* last = nullptr;
        for (unsigned i = 0; i < kSeats; ++i) {
            const SeatRun& s = seats_[i];
            if (s.in ? !s.done : held_ >> i & 1) return kNone;
            if (s.in && (!last || (int32_t)(s.lastMs - last->lastMs) > 0)) last = &s;
        }
        if (!last) return kNone;
        end(last->lastMs);
        return kEnded;
    }
    void end(uint32_t ms) {
        Round& r = rounds_[count_ - 1];
        r.endMs = ms ? ms : 1;   // 0 means running
        lastEnd_ = ms;
        state_ = format_.autoS && !r.final ? State::Waiting : State::Idle;   // a final ends the session's run
        nextMs_ = ms + format_.autoS * 1000u;
        ++changes_;
    }

    Format format_;
    State state_ = State::Idle;
    Round rounds_[kRounds];
    unsigned count_ = 0;
    uint32_t nextN_ = 1;
    SeatRun seats_[kSeats];
    uint8_t held_ = 0;
    uint32_t nextMs_ = 0, lastEnd_ = 0;
    uint32_t changes_ = 0;
    uint8_t id_ = 1;
};

}  // namespace racelogic
