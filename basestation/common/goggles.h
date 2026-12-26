// Lap times in pilots' HDZero goggles: a line with what the pilot has chosen
// (Show), for a few seconds after each lap. The base station's own
// Wi-Fi radio sends them (station/src/goggle_radio.h) to the ExpressLRS
// Backpack in the goggles.
//
// What the Backpack takes (its behaviour, from version 1.3.0 on): ESP-NOW on
// Wi-Fi channel 1, not encrypted, from a sender whose MAC address is the UID
// it is bound to; in it MSP v2 packets of at most 64 bytes of payload. It
// hands kSetOsd on to the goggles, which keep a grid of kRows x kCols of
// their own for it: clear, write a string, draw. Where the flight controller
// writes a character, that one is shown. One ESP-NOW packet holds all three
// commands, so a text comes whole or not at all.
//
// The goggles' clock, for the dates of recordings: kSetClock with the local
// time, now and then, once a page has given its time zone. Backpack 1.5.9
// and older ignore it over the air; one with ExpressLRS/Backpack#231, which
// is not merged, hands it on.
//
// The UID is the start of the MD5 of the binding phrase, as ExpressLRS makes
// it, and is shown on the goggles' Connections page. It is all that is kept,
// and the API says only that a pilot has one.
//
//   GET  /api/goggles   {"row","min_lap","max_lap" (ms), "pilots":[ids that
//                       have a UID], "seats":[8 ids or null],
//                       "show":[each pilot's choice, a sum of Show],
//                       "lines":[each pilot's [line, seconds since it was sent]],
//                       "silent":[ids], "radio":{"on","sent","answered","error"}}
//                       lines: with null for the seconds it is an example, as
//                       none was sent since the start or a new choice. Neither
//                       a test nor the clearing changes it.
//                       silent: nobody acknowledged their last kSilentTexts
//                       texts or anything since, so the goggles did not get them.
//                       answered counts the packets some receiver with the
//                       address acknowledged: a radio's Backpack bound to the
//                       same phrase does too, so it is not proof the goggles
//                       got them.
//   POST /api/goggles   what is given, all of it or, with an error, none:
//                       pilot=<id> and one of uid=a,b,c,d,e,f |
//                         phrase=<UTF-8 bytes in hex> | forget=1 |
//                         show=<0-31> (at most three of Show) |
//                         test=1 (the example, for that choice) |
//                         to=<id> (its UID and choice are that pilot's from
//                         now on; not if that one has a UID. It has no seat
//                         until it is named) |
//                         so_far=<boot>,<upto>,<n>,<best>,<row3>,<a>,<b>,
//                         <last>,<doubt> [&round=<start ms>]
//                       so_far: how the pilot stands, outside rounds or in the
//                         one that goes on, when a lap was taken out, put back
//                         or given to another: what is counted goes on from
//                         there. Whole numbers, times in ms, 0 for none. boot
//                         and upto: the timer's start and the newest pass the
//                         page has. n, best, row3: laps, best lap, best three
//                         in a row. a, b: the last two laps, the latest last,
//                         that a third can join. last: the pass on the pilot's
//                         channel now that the next lap runs from, 0 if that
//                         one begins a run. doubt: 1 if the timer doubts it.
//                         409 when it does not fit what is here (any more):
//                         the page sends it anew after its next answer.
//                       seats=<id>,<id>,... (8, empty for nobody, * as it
//                         is; naming the pilot a seat has changes nothing)
//                       row=0-17 | min_lap=&max_lap= (ms) |
//                       fresh=1 or <id>,<id>,... (a new session: all bests,
//                         or theirs, and lap numbers start again, and the first pass from
//                         now on is no lap; a round goes on)
//
// A pilot id is the page's own, kIdLen letters, digits, - and _ at most. A
// seat whose pilot the page has not named gets nothing, and only passes made
// after it named them count, so nobody is shown another pilot's lap.
//
// Laps are worked out here, so no page needs to be open, by the page's rules
// (web/index.html: roundView in a round, flown outside one).
// No Arduino here: test/test_goggles.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "base_link.h"

namespace goggles {

constexpr unsigned kRows = 18, kCols = 50;
constexpr uint16_t kSetOsd = 0x00B6, kSetClock = 0x030E;
constexpr size_t kMaxPayload = 64;        // a longer one runs over the Backpack's buffer
constexpr unsigned kPilots = 16;
constexpr unsigned kIdLen = 24;
constexpr size_t kTextLen = 42;           // the longest line there can be: see lineText()
constexpr size_t kMaxFrame = 3 * 9 + 1 + 4 + kTextLen + 1;   // clear, write and draw in one packet

// A packet begins while the modem sends a poll, from kIntoPollMs after it was
// given to the modem, over a UART, until sendUntilMs(). The poll's last part is
// kept free, as a packet nobody acknowledges is sent again. The shortest polls,
// at the faster speed (crew.h), have room for the one that begins at once.
constexpr uint32_t kIntoPollMs = 8, kBeforeEndMs = 25, kOneMs = 3;
constexpr uint32_t sendUntilMs(uint32_t pollMs) {
    return pollMs > kIntoPollMs + kOneMs + kBeforeEndMs ? pollMs - kBeforeEndMs : kIntoPollMs + kOneMs;
}
constexpr uint32_t kShowMs = 5000;        // on the screen
constexpr uint32_t kLateMs = 5000;        // a lap that comes later than this after its pass is not shown
constexpr unsigned kSends = 2;            // each text and each clear, in different polls
constexpr unsigned kSilentTexts = 2;      // so many without an answer: the goggles are silent
constexpr uint32_t kClockEveryMs = 10 * 60000;
constexpr size_t kMaxPhrase = 64;
constexpr long kMaxLapMs = 3600000;

struct Uid {
    uint8_t b[6] = {};
    bool operator==(const Uid& o) const {
        for (unsigned i = 0; i < 6; ++i) if (b[i] != o.b[i]) return false;
        return true;
    }
};
// "1,2,3,4,5,6". The first byte's lowest bit is cleared, as the Backpack
// does: a sender's address has it 0. False for anything else, and all zeros.
bool parseUid(const char* text, Uid* out);
// The UID of a phrase, given in hex. md5: of n bytes, 16 out.
using Md5 = void (*)(const uint8_t* data, size_t n, uint8_t* out);
bool phraseUid(const char* hex, Md5 md5, Uid* out);

// The packet that shows text in the middle of the row, or, with an empty
// one, clears it. Returns its size, 0 if it does not fit.
size_t frame(unsigned row, const char* text, uint8_t* out, size_t cap);

// The packet that sets the clock to a local time, ms since 1970.
size_t clockFrame(int64_t localMs, uint8_t* out, size_t cap);

// A time in hundredths of a second, rounded as the page does.
uint32_t hundredths(uint32_t ms);

// What a pilot can choose to see, in the line's order. A choice is a sum.
enum Show : uint8_t {
    kNumber = 1,   // "LAP 7"
    kLast = 2,     // "12.34"
    kGap = 4,      // "+0.35": to the best before this lap
    kBest = 8,     // "BEST 11.99", this lap counted too
    kRow = 16,     // "3 IN ROW 36.90": the best three laps in a row, this one counted too
};
constexpr uint8_t kShowAtFirst = kLast | kGap;
bool validShow(long show);   // at most three of them

// Laps after each other, by the page's rules (web/js/lineups.js, race.js): a
// lap that the timer doubts has a number, but is no best and breaks the row.
struct Tally {
    uint16_t n = 0;
    uint32_t best = 0, row = 0;   // ms, 0 none
    uint32_t a = 0, b = 0;        // the last two laps, the latest in b, that a third can join
    void lap(uint32_t ms, bool sure);
    void cut() { a = b = 0; }     // the next lap follows on none of these
};
// One lap, as it is shown.
struct Line {
    uint16_t n = 0;
    uint32_t lap = 0, before = 0, best = 0, row = 0;   // ms, 0 none. before: the best before it, 0 also for a doubted lap
};
constexpr Line kExample = {7, 12340, 11990, 11990, 36900};
// What there is of it that show asks for, with two spaces between, or one in
// kShowAtFirst's. A lap is an hour at most, so the longest is
// "LAP 65535  BEST 3600.00  3 IN ROW 10800.00". out: kTextLen + 1.
void lineText(uint8_t show, const Line& line, char* out);

// The pilots' choices as they are kept over restarts, beside Settings: an
// older version loses the UIDs if that block is another. The older one can
// have put another pilot in a place meanwhile, so each has a mark of whose it is.
struct Shows {
    static constexpr uint8_t kVersion = 1;
    uint8_t version = kVersion;
    uint8_t show[kPilots] = {};
    uint32_t whose[kPilots] = {};
};

// What is kept over restarts, as one block.
struct Settings {
    static constexpr uint8_t kVersion = 1;
    struct Pilot {
        char id[kIdLen + 1] = {};   // empty: free
        Uid uid;
    };
    struct Seat {
        int8_t pilot = -1;          // index in pilots
        bool placed = false;        // sinceMs is known
        uint16_t boot = 0;          // the timer boot sinceMs is of
        uint32_t sinceMs = 0;       // their passes count from here, on the timer's clock
    };
    uint8_t version = kVersion;
    uint8_t row = 4;
    uint32_t minLapMs = 4000, maxLapMs = 60000;   // outside a round, as the page's own
    Pilot pilots[kPilots];
    Seat seats[gate::kSeats];

    bool any() const {
        for (const Pilot& p : pilots) if (p.id[0]) return true;
        return false;
    }
    int find(const char* id) const;
    bool valid() const;
};

// What the radio says for the API.
struct Radio {
    bool on = false;
    uint32_t sent = 0, answered = 0;
    const char* error = nullptr;
};

class Goggles {
public:
    Goggles() { memset(shows_, kShowAtFirst, sizeof shows_); }
    // Kept settings; false, and the defaults, if they are none of these.
    bool restore(const void* data, size_t n);
    const Settings& settings() const { return s_; }
    // After it, the kept choices. Whoever has none in there, or one that is
    // none, gets kShowAtFirst.
    void restoreShows(const void* data, size_t n);
    Shows shows() const;
    // One API request; *save: the settings or the choices changed. JSON in
    // out, the HTTP status back.
    int api(const char* method, const char* form, const base::Link& link, uint32_t nowMs, Md5 md5, const Radio& radio,
            bool* save, char* out, size_t cap, size_t* len);
    // The link's new passes.
    void follow(const base::Link& link, uint32_t nowMs);
    // The next packet to send now, at most one for each pilot in a poll
    // (round: a number for it). False when there is none.
    bool next(uint32_t nowMs, uint32_t round, Uid* to, uint8_t* out, size_t* n);
    // What became of it: whether a receiver acknowledged it.
    void told(bool answered);

private:
    struct Run {          // a seat, outside rounds
        bool on = false;
        bool doubt = false;      // of its last pass
        uint32_t lastMs = 0;
        bool haveFrom = false;   // a new session began at fromMs, on the timer's clock
        uint32_t fromMs = 0;
    };
    struct InRound {      // a seat, in the round that started at startMs
        bool any = false;
        uint32_t startMs = 0;
        bool in = false, done = false, doubt = false;   // doubt: of the last pass
        uint32_t lastMs = 0;
        Tally laps;
    };
    struct Past {         // a pilot's
        Tally laps;       // outside rounds
        bool any = false;
        uint32_t newestMs = 0;   // of their passes, counted or not
    };
    struct Screen {       // a pilot's
        Line line, sent;        // to be shown, and the last lap that was
        bool test = false, clear = false;   // line is the example; it is to go away
        uint8_t sends = 0;      // left of either
        bool shown = false;     // line went out at shownMs and is to be cleared
        bool haveSent = false;
        uint32_t shownMs = 0, sentMs = 0;
        uint32_t round = 0;     // of its last packet
        bool haveRound = false;
        uint32_t clockMs = 0;   // when the clock was last sent
        bool haveClock = false;
        bool heard = false;     // a packet since line came was acknowledged
        uint8_t missed = 0;     // texts in a row of which none was
    };
    const char* change(const char* form, const base::Link& link, uint32_t nowMs, Md5 md5, bool* save);
    const char* soFar(int pilot, const char* text, const char* form, const base::Link& link);
    void place(Settings::Seat& seat, const base::Link& link) const;
    void pass(const base::Link& link, const gate::Pass& p, uint32_t nowMs);
    void show(int pilot, const Line& line, bool test);

    Settings s_;
    uint32_t assignedMs_[gate::kSeats] = {};   // when the page named the seat's pilot, this clock
    Run runs_[gate::kSeats];
    InRound rounds_[gate::kSeats];
    Past past_[kPilots];
    uint8_t shows_[kPilots];
    Screen screens_[kPilots];
    int last_ = -1;            // whose the packet last given out is, -1 nobody's any more
    bool lastOfText_ = false;  // and the text goes out no more after it
    uint32_t run_ = 0, next_ = 1;
    uint16_t boot_ = 0;
    uint16_t net_ = 0;   // the timer's (Link::net), 0: none yet
    bool haveLocal_ = false;
    int64_t localMs_ = 0;      // the time of day at localAtMs_
    uint32_t localAtMs_ = 0;
};

}  // namespace goggles
