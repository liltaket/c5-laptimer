// Lap times in pilots' HDZero goggles: a pilot's last lap and its difference
// to their best, for a few seconds after each pass. The base station's own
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
//                       "silent":[ids], "radio":{"on","sent","answered","error"}}
//                       silent: nobody acknowledged their last kSilentTexts
//                       texts or anything since, so the goggles did not get them.
//                       answered counts the packets some receiver with the
//                       address acknowledged: a radio's Backpack bound to the
//                       same phrase does too, so it is not proof the goggles
//                       got them.
//   POST /api/goggles   what is given, all of it or, with an error, none:
//                       pilot=<id> and one of uid=a,b,c,d,e,f |
//                         phrase=<UTF-8 bytes in hex> | forget=1 | test=1 |
//                         to=<id> (its UID is that pilot's from now on; not if
//                         that one has a UID. It has no seat until it is named) |
//                         best=<ms> (outside rounds, 0 none: a lap was
//                         taken out)
//                       seats=<id>,<id>,... (8, empty for nobody, * as it
//                         is; naming the pilot a seat has changes nothing)
//                       row=0-17 | min_lap=&max_lap= (ms) |
//                       fresh=1 or <id>,<id>,... (a new session: all bests,
//                         or theirs, start again, and the first pass from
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

#include "base_link.h"

namespace goggles {

constexpr unsigned kRows = 18, kCols = 50;
constexpr uint16_t kSetOsd = 0x00B6, kSetClock = 0x030E;
constexpr size_t kMaxPayload = 64;        // a longer one runs over the Backpack's buffer
constexpr unsigned kPilots = 16;
constexpr unsigned kIdLen = 24;
constexpr size_t kTextLen = 24;           // the longest two times there can be, with a sign between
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
// "12.34", or with a best before it "12.34 +0.35". out: kTextLen + 1.
void lapText(uint32_t lapMs, uint32_t bestMs, char* out);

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
    // Kept settings; false, and the defaults, if they are none of these.
    bool restore(const void* data, size_t n);
    const Settings& settings() const { return s_; }
    // One API request; *save: the settings changed. JSON in out, the HTTP
    // status back.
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
        uint32_t lastMs = 0;
        bool haveFrom = false;   // a new session began at fromMs, on the timer's clock
        uint32_t fromMs = 0;
    };
    struct InRound {      // a seat, in the round that started at startMs
        bool any = false;
        uint32_t startMs = 0;
        bool in = false, done = false;
        uint16_t laps = 0;
        uint32_t lastMs = 0, bestMs = 0;
    };
    struct Screen {       // a pilot's
        char text[kTextLen + 1] = {};
        uint8_t sends = 0;      // left of text
        bool shown = false;     // text went out at shownMs and is to be cleared
        uint32_t shownMs = 0;
        uint32_t round = 0;     // of its last packet
        bool haveRound = false;
        uint32_t clockMs = 0;   // when the clock was last sent
        bool haveClock = false;
        bool heard = false;     // a packet since text came was acknowledged
        uint8_t missed = 0;     // texts in a row of which none was
    };
    const char* change(const char* form, const base::Link& link, uint32_t nowMs, Md5 md5, bool* save);
    void place(Settings::Seat& seat, const base::Link& link) const;
    void pass(const base::Link& link, const gate::Pass& p, uint32_t nowMs);
    void show(int pilot, const char* text);

    Settings s_;
    uint32_t assignedMs_[gate::kSeats] = {};   // when the page named the seat's pilot, this clock
    Run runs_[gate::kSeats];
    InRound rounds_[gate::kSeats];
    uint32_t best_[kPilots] = {};              // outside rounds, 0 none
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
