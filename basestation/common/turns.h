// Whose turn it is on a channel that several sets share. There is no master
// and no common clock: every base station hears where each packet ends, and
// works out the same order from that.
//
// Each timer polled is one place in a ring, in the order of the pairs' nets,
// so a base station with three timers has three places. When a poll has its
// answer, or has waited for it in vain, the next place in the ring may start
// at once, the one after it kSlotMs later if nothing was heard until then,
// and so on, round and round for as long as it is quiet. A place that lets
// kSkips turns in a row go by (an idle set) is left out, but offered one
// every kOfferMs.
//
// The ring has one place more, net 0: a guest's, offered every kGuestMs.
// Everybody hears the pause, and knows when the next will be. A base station
// on its own offers it only for kMetMs after a poll without an answer. Whoever
// is not in the ring takes that turn, or waits for silence. Where none is
// offered it runs over a poll now and then, until one is. Newcomers that met
// each let some of the guest's turns go by. A base station that has a place
// already gives it to another timer of its own instead.
//
// Two whose polls met both hear nothing, and go on with the next in the ring as
// if nobody had answered. Each has itself as the last one, so they would meet
// again and again: who asked in vain and has heard nobody since, though others
// have turns, begins at its turn, or once or twice kApartMs later, by chance.
//
// A timer that is off is greeted (a hello) now and then, and has no place: its
// turns would go by unused. An answer gives it one.
//
// Base stations out of each other's range cannot hear whose turn it is. A
// timer in range of both does, and says how many it hears besides its own
// (gate_link.h): for each its base station does not hear itself, it stays
// silent for kUnheardMs after every answer. Its own that it has asked lately on
// this channel are among those that the timer counts, also one that says
// nothing and one given up since. So is one that this base station has heard
// itself within kKnownMs, whether or not it has a place now.
//
// The ring is that of one channel. A place on another one stands as it was, for
// as long as it would unheard here: the way back from a short look elsewhere is
// to the same ring.
//
// No Arduino or ESP-IDF here: test/test_shared_air.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace base {

class Turns {
public:
    Turns() { ring_[0].used = true; }
    void seed(uint32_t s) { random_ = s; }
    // The longest a poll's answer takes from the poll's end.
    void replyWait(uint32_t ms) { replyWaitMs_ = ms; }
    // Another set's packet has ended: a poll (or a hello), or an answer.
    void heard(uint16_t net, bool asks, uint32_t nowMs, bool hello = false);
    // This base station's own poll to net begins; it was answered, or not.
    void sent(uint16_t net, uint32_t nowMs, bool hello = false);
    void ended(uint16_t net, bool answered, uint32_t nowMs);
    // It is not waited for any more.
    void dropped(uint16_t net) { if (onAir_ && last_ == net) onAir_ = false; }
    // How many sets that timer hears, besides its own base station's polls to it.
    void told(uint16_t net, unsigned hears);
    // Whether the poll to net may begin now; asked as long as one is due.
    bool mine(uint16_t net, uint32_t nowMs);
    // How many places others have; and how many there are besides one's own.
    unsigned others(uint32_t nowMs) const;
    unsigned places(uint32_t nowMs) const;
    // No other set is on the channel, as far as this one and its timers hear,
    // nor was there one within kKnownMs.
    bool alone(uint32_t nowMs) const;
    // The last poll had no answer, whoever it was to.
    bool lost() const { return lost_; }
    // At the faster speed (crew.h) nobody else can hear a turn offered, and
    // what was lost before says nothing of it.
    void near(bool on) {
        near_ = on;
        if (on) lost_ = 0;
    }
    // Whether another timer of its own than net's answers.
    bool ownBeside(uint16_t net, uint32_t nowMs) const;
    void forget(uint16_t net);   // it is not polled any more
    // The channel the radio is on: on another one are others. Where there was
    // somebody lately it listens first.
    void tune(uint32_t khz, uint32_t nowMs);
    uint32_t khz() const { return khz_; }

    static constexpr uint32_t kSlotMs = 400;    // a poll and its answer, and the time to have heard one of them
    static constexpr uint32_t kApartMs = 200;   // the longest poll and the time to have heard it, for two that did not begin in quite the same moment
    static constexpr uint32_t kLateMs = 15;     // later than this into its slot nobody starts
    static constexpr uint32_t kThereMs = 30000;
    static constexpr uint32_t kOfferMs = 1000;
    static constexpr uint32_t kSkips = 2;
    static constexpr uint32_t kGuestMs = 2000;
    static constexpr uint32_t kGuestSlotMs = 300;   // a hello and its answer: not everybody may hear the hello
    static constexpr uint32_t kUnheardMs = 600, kJitterMs = 100;
    static constexpr uint32_t kKnownMs = 60000;   // another set is still about, though it has no place
    static constexpr uint32_t kLeftMs = 22000;   // so long a timer may count a net not asked for any more, and say so

private:
    static constexpr unsigned kPlaces = 24;
    static constexpr uint32_t kAskedMs = 5;       // mine() is called at least so often
    static constexpr uint32_t kOwnWaitMs = 500;   // then another place of one's own is lent
    static constexpr uint32_t kRandomMs = 300;
    static constexpr uint32_t kOnceMs = 5000;     // a place heard only once: made-up nets do not fill the ring
    static constexpr uint32_t kNoOfferMs = 2500;  // and a slot for each place: offers come sooner than that, if at all
    static constexpr uint32_t kTakes = 4;         // a turn that is not offered is taken one time in so many
    static constexpr uint32_t kMetMs = 10000;     // so long after a lost poll one that is alone offers the guest's turn
    static constexpr uint32_t kPollMs = 90;       // no poll is shorter
    struct Place {
        uint16_t net = 0;
        bool used = false, own = false;
        uint32_t khz = 0;                   // on that channel; the guest's is on any
        bool heard = false;                 // a poll of it, or an answer to its own, at heardMs; its own polls after that too
        bool again = false;                 // and one before that
        bool greeted = false;               // only a hello since: no place
        bool asked = false;                 // its own: mine() was called at askedMs, first at sinceMs
        uint8_t skipped = 0;                // turns let go by in a row, the last at leftMs
        uint8_t told = 0;
        uint32_t heardMs = 0, leftMs = 0, askedMs = 0, sinceMs = 0;
    } ring_[kPlaces];                       // the first is the guest's
    struct Asked {
        uint16_t net = 0;
        uint32_t khz = 0, ms = 0;
    } asked_[12];                           // its own, on each channel, last at ms
    uint32_t replyWaitMs_ = 300;
    bool near_ = false;
    uint32_t random_ = 1;
    bool onAir_ = false;       // a poll of this one's, or its answer
    bool have_ = false;        // anything heard or sent yet
    uint16_t last_ = 0;        // whose exchange was the last
    uint32_t freeMs_ = 0;      // and when it is over
    uint32_t sinceMs_ = 0;     // the first packet, heard or sent
    bool heardSince_ = false;  // somebody, since the last poll of this one's began
    uint32_t khz_ = 0;
    bool company_ = false;     // somebody heard, on any channel, at companyMs_
    uint32_t companyMs_ = 0;
    uint32_t extraMs_ = 0;     // this one waits so much more
    unsigned lost_ = 0;        // polls in a row
    bool anyLost_ = false;     // the last at lostMs_
    uint32_t lostMs_ = 0;
    uint32_t letGo_ = 0;       // so many of the guest's turns more
    uint32_t triedMs_ = 0;     // the guest's turn looked at last, and whether it is taken
    bool try_ = false;
    uint32_t tossMs_ = 0, laterMs_ = 0;   // so much later it begins after the exchange that ended at tossMs_
    uint32_t rnd();
    bool there(const Place& p, uint32_t nowMs) const { return p.net && p.khz == khz_ && p.heard && !p.greeted && nowMs - p.heardMs < (p.again ? kThereMs : kOnceMs); }
    // Another's, heard lately on this channel.
    bool about(const Place& p, uint32_t nowMs) const { return p.net && !p.own && p.khz == khz_ && nowMs - p.heardMs < kKnownMs; }
    bool in(const Place& p, uint32_t nowMs) const {
        if (p.used && !p.net) return freeMs_ - p.leftMs >= kGuestMs;   // due when the pause began, for everybody
        return there(p, nowMs) && (p.skipped < kSkips || nowMs - p.leftMs >= kOfferMs);
    }
    bool wants(const Place& p, uint32_t nowMs) const { return p.own && p.khz == khz_ && p.asked && nowMs - p.askedMs <= kAskedMs; }
    // From the last one's place to net's, which itself comes last.
    uint16_t steps(uint16_t net) const { return (uint16_t)(net - last_ - 1); }
    Place& place(uint16_t net, uint32_t nowMs);
    void polled(uint16_t net, bool own, uint32_t nowMs);
    unsigned unheard(uint32_t nowMs) const;
    bool turnOf(uint16_t net, uint32_t since, uint32_t nowMs) const;
};

}  // namespace base
