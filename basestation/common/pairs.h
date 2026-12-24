// The base station's side of being paired: the timers it holds, making a pair
// with a new one (firmware/src/pairing.h), and the channel its radio is on.
//
// It holds kTimers at most and follows one of them, the one in use. A timer
// is its own, or borrowed from another base station's owner; the timer says
// which (keeper.h). Its own may be lent: it is then only told who has it,
// until it is taken back.
//
// The channels are the timer's (firmware/src/pair_record.h). Everybody's is
// where unpaired timers are, and where updates run. A pair has one of the
// others: the quietest for its first timer, and the same for the next, so that
// they can be followed at once. A timer that does not answer may be on either,
// as in an update, so the link then looks on both.
//
// Pairs from before that are on different ones. The one in use is moved to
// where more of the others are, once nothing goes on: this end stores where it
// is told to go, tells it, and looks for it there and where it was until it has
// answered. Only that answer changes the channel stored here. Whatever is lost
// or restarts between, the timer is on one of the two. It is not moved away
// from others that answer to where none has answered for half an hour.
//
// One of its own that has been silent for long is looked for on all channels.
//
// Add, in this order: the pair is stored as pending, the timer stores it and
// says so, then it is one of this one's and in use. If the timer says nothing
// for kAddForMs the link goes on as before, but the pending pair stays
// stored: the timer may have it, and then nobody else has its key. It goes
// only once it is stored in its place, or when told to, and no other pair is
// made meanwhile: it is asked again, or given up. A base station that
// starts again asks again by itself, unless it has another timer in use, which
// would wait for that.
//
// /api/pair:
//   GET   {"ok":true,"state":"unpaired|paired|damaged","id":"1A2B3C4D" or null,"khz":2482600,
//          "owner":"Kim","pending":"1A2B3C4D" or null,"damaged":0,
//          "step":"idle|finding|exchanging|row|adding|added|taking|forgetting|failed","why":null or a text,
//          "timers":[{"id":"1A2B3C4D","name":"Back field","use":true,"borrowed":false,"kept":true,"owner":"","lent":null or {"to":"Alex","round":false,"age_s":3}}],
//          "found":[{"id":"1A2B3C4D","rssi":-60,"state":"free|borrow|locked|mine","no":null or a text,"owner":""}],
//          "older":false,"row":["red","blue","white","blue"] or null,"row_ms":4210,"left_s":15,
//          "aside":null or {"id":"1A2B3C4D","left_s":300}}
//         row_ms: how long the timer has shown its row, for a page that blinks in
//         step with it (kRowLeadMs in signals.h), 0 without one;
//         older: there may be a timer near with firmware from before pairing, which
//         this one does not reach while it has a pair. A guess: one may be missed,
//         or somebody else's answer taken for it;
//         state, id, khz: of the one in use; damaged: nothing is sent, as the
//         one in use cannot be read; "damaged":N so many cannot;
//         owner: this base station's; a timer's owner: a borrowed one's;
//         name: given here, for this end only; kept: its own page can no longer
//         remove this one as its owner, null for a borrowed one;
//         lent: as it last said, age_s ago; pending: a timer that may have
//         been added; a found one's state: without an owner, opened for
//         somebody to borrow, not opened, or held here already. A borrowed one that
//         did not answer before the search is "locked": its owner may have taken it back
//         aside: the timer that waits, see do=aside. Meanwhile none is in use, and
//         state, id and khz say so; left_s: until it is in use again by itself
//   POST  only the computer with the cable reaches this:
//         do=find                  look for timers, kFindMs long; one that is
//                                  in use with its own base station may be missed
//         do=blink&id=1A2B3C4D     that one shows a row of colours, and so does the page. Not one that
//                                  is held here, nor with one pending: forget that or give it up first
//         do=add                   the rows are the same; or asks the pending one again
//         do=cancel                nothing of it, nor of taking it back; &alone=1: also
//                                  gives up a pending pair
//         do=use&id=               follow that one
//         do=aside                 the one in use waits, still held, and the link is on everybody's
//                                  channel: for a timer with firmware from before pairing, to
//                                  update it. Until that is done, another one is in use, kAsideMs
//                                  without an update or a pairing, or a start of this one
//         do=take[&id=]            that one back from whoever borrows it: kTakeMs at most. It is then
//                                  the one in use, as without id
//         do=forget[&id=]          both ends forget the pair, a borrowed one is given back. One that is
//                                  not in use is so until it has answered; &alone=1: this end only;
//                                  &damaged=1: those that cannot be read
//         do=name[&id=]&name=      what this base station calls it. Names go as they are
//                                  written, UTF-8 without escapes
//         do=owner&name=Kim        whose base station this is: anybody who searches sees it on its timers
//
// Nothing of a key is ever in an answer. No Arduino or ESP-IDF here:
// test/test_pairs.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../../firmware/src/pair_record.h"
#include "../../firmware/src/pairing.h"
#include "base_link.h"
#include "lap_copy.h"

namespace base {

class Pairs : public LapCopy::Timers {
public:
    static constexpr unsigned kTimers = 8;
    static constexpr unsigned kPending = kTimers;   // the place of one being added
    static constexpr unsigned kPlaces = kTimers + 1;
    // The record, what it is to the timer (kBorrowed, kKept), its owner's name
    // and its own.
    static constexpr size_t kStored = pairing::kRecordBytes + 1 + 2 * pairing::kOwnerBytes;
    class Keep {
    public:
        virtual ~Keep() = default;
        // Its size, 0: there is none. Not to be read: any other than kStored.
        virtual size_t load(unsigned place, uint8_t (&stored)[kStored]) = 0;
        virtual bool save(unsigned place, const uint8_t* stored, size_t n) = 0;   // n = 0: gone
        virtual uint8_t loadUse() = 0;   // the place in use, or anything
        virtual bool saveUse(uint8_t place) = 0;
        virtual void loadOwner(char (&name)[pairing::kOwnerBytes + 1]) = 0;   // or ""
        virtual bool saveOwner(const char* name) = 0;
    };
    // Those that follow the other timers held here (crew.h).
    class Others {
    public:
        virtual ~Others() = default;
        // The timer of that place is to have the link of the one in use, which
        // is another still. False: it is not followed.
        virtual bool change(unsigned place) = 0;
        // Why the radio may not be taken from them now, or null.
        virtual const char* raceHold(uint32_t nowMs) const = 0;
    };
    void followedBy(Others* others) { others_ = others; }
    Pairs(Link& link, seal::Random random, Keep& keep) : link_(link), random_(random), keep_(keep), exchange_(random) {}

    // Once, at the start: with what is stored.
    void begin(uint32_t nowMs);

    // Pairing has the radio: the link sends nothing.
    bool active() const;
    // A timer is being forgotten, maybe not the one in use: it has the link
    // meanwhile, and would get what is meant for the other.
    bool forgetting() const { return forgetting_; }
    // The timer in use is being taken back from whoever borrowed it.
    bool taking() const { return taking_; }
    // The id of the one in use, 0: none.
    uint32_t inUse() const { return paired() ? held_[use_].record.id : 0; }
    // A timer that is held, by its place; false: there is none.
    struct Timer {
        uint32_t id = 0;
        const char* name = "";
        const seal::Pair* pair = nullptr;   // never in an answer
        uint8_t channel = 0;
        bool use = false;
    };
    bool timer(unsigned place, Timer* t) const;
    // All of them, the pending one too. -1: one cannot be read (LapCopy).
    int pairedIds(uint32_t (&id)[kMost]) override;
    // The channel of the pair in use, 0 without one; and whether the radio is
    // wanted there, for this one's other timers too.
    uint8_t channel() const { return paired() ? held_[use_].record.channel : 0; }
    bool home() const { return paired() && !active() && khz_ == pairing::khz(channel()); }
    // Whether a timer may be moved now: not beside an update, nor by firmware
    // that may go back to one that would not look for it there.
    void mayMove(bool may) { mayMove_ = may; }
    // Another timer held here answers on its own link, and that link is gone.
    void heard(unsigned place, Link& link, uint32_t nowMs);
    void left(unsigned place) { held_[place].ownerSent = false; }
    // Another timer held here answers on that channel (crew.h): the one in use
    // is looked for on everybody's for one poll at a time only. awaiting: its
    // answer may still come. flown: somebody flies at one of them. near: they are at the faster speed, and the radio
    // stays with them.
    void beside(bool up, bool awaiting, bool flown, bool near) { besideUp_ = up, besideAwaits_ = awaiting, besideFlown_ = flown, besideNear_ = near; }
    // The link may not talk at all: what it holds cannot be read.
    bool closed() const { return !paired() && aside_ == kTimers && damaged(); }
    size_t poll(uint32_t nowMs, uint8_t* out, size_t cap);
    void sendDone(uint32_t nowMs) { exchange_.sendDone(nowMs); }
    // True if it was one for this.
    bool received(const uint8_t* data, size_t n, int rssi, uint32_t nowMs);
    // Often; and where the radio should be then, between packets. fast: the
    // update's fast mode is on. away: an update has the timer on everybody's
    // channel; it is looked for there first.
    // moving: it may have left without a word (ota_update.h).
    uint32_t khz(bool fast, bool away, bool moving, uint32_t nowMs);
    // As often: whether a timer's update runs, and whether the last one was
    // done and kept. The end of what do=aside began.
    void updating(bool active, bool done, uint32_t nowMs);

    // hold: why there is no pairing now (an
    // update), or null.
    int api(const char* method, const char* form, const char* hold, uint32_t nowMs, char* out, size_t cap, size_t* len);

private:
    using State = pairing::Base::State;
    static constexpr uint32_t kAddForMs = 30000;  // for the timer to confirm
    static constexpr uint32_t kTakeMs = 60000;    // for a lent one to listen here
    static constexpr uint32_t kForgetMs = 15000;  // for the timer to be found, before it is told
    static constexpr uint32_t kOwnerAgainMs = 10000;
    static constexpr uint32_t kBackMs = 15000;    // for the one in use to answer again after a search or an update of another
    static constexpr uint32_t kAsideMs = 5 * 60000;
    static constexpr uint32_t kListenMs = 3000;   // on each channel: longer than an idle set's poll gap
    // For a timer that does not answer: so many polls where it should be (it
    // answered there last, or an update takes it there), then one on the
    // other channel, which it answers if it is there. Sooner while an update
    // moves it.
    static constexpr unsigned kLookPolls = 4, kMovingPolls = 3;
    static constexpr unsigned kLentBeside = 10;   // one that is lent, while another timer held here answers
    static constexpr unsigned kTakePolls = 20;    // one that is lent listens where it should be for a moment only
    static constexpr unsigned kGonePolls = 10;    // so many lost, and where it answered last says nothing
    static constexpr unsigned kLostPolls = 60;    // and so many, that it may be on any: then it is looked for
    static constexpr unsigned kLostLooks = 20;    // there too, in so many of each kLostPolls. Others use those channels
    static constexpr uint32_t kHeardMs = 1800000; // one that answered so long ago is maybe put away
    // A move: only after so long without two polls lost in a row and with
    // nothing to do, and after one that failed not before so long, each time
    // longer, or the timer has started again: it may have other firmware.
    static constexpr uint32_t kSteadyMs = 20000;
    static constexpr uint32_t kMoveAgainMs = 10 * 60000, kMoveAgainMaxMs = 6 * 3600000;
    struct Held {
        enum class Is : uint8_t { Empty, Good, Damaged } is = Is::Empty;
        bool borrowed = false, kept = false;
        bool heard = false;   // since this one started, the last time at heardMs
        uint32_t heardMs = 0;
        uint8_t to = 0;   // the channel it was told to go to, or is about to be: it may be there. 0: none
        pairing::Record record;
        char owner[pairing::kOwnerBytes + 1] = "";   // a borrowed one's
        char name[pairing::kOwnerBytes + 1] = "";
        Link::Lent lent;   // of its own, as it last said
        bool ownerDue = true, ownerSent = false;   // it does not have the owner's name yet; it was told, at ownerMs
        uint32_t ownerMs = 0;
        void clear();
    };
    Link& link_;
    seal::Random random_;
    Keep& keep_;
    Others* others_ = nullptr;
    pairing::Base exchange_;
    Held held_[kPlaces];          // the last: the pending one. The timer may have it
    unsigned use_ = kTimers;      // or none
    unsigned aside_ = kTimers;    // the one that waits meanwhile, or none. Never stored
    uint32_t asideMs_ = 0;        // when that was last of use
    bool updated_ = false;        // an update has run since
    bool linked_ = false;         // the one in use answers, or did until the radio was needed elsewhere, last at awayMs_
    uint32_t awayMs_ = 0;
    bool adding_ = false;         // the pending one is asked, since addMs_
    uint32_t addMs_ = 0;
    bool forgetting_ = false;     // the timer in use, since forgetMs_
    bool asked_ = false;          // it is told
    uint32_t forgetMs_ = 0;
    unsigned back_ = kTimers;     // the one in use before and after that, or none
    bool taking_ = false;         // and so, since takeMs_
    uint32_t takeMs_ = 0;
    uint32_t answers_ = 0;        // of the timers found, the one that answered this link just before
    char owner_[pairing::kOwnerBytes + 1] = "";
    const char* why_ = nullptr;   // of a step that failed here
    // choosing a channel, while the row is on the page
    uint32_t listenMs_ = 0;
    uint8_t listenOn_ = 0;        // 1 to kChannels - 1; 0: not yet; kChannels: done
    unsigned heard_[pairing::kChannels] = {};
    bool wanted_ = false;         // Add was pressed before it was done
    // looking for the timer
    enum class On : uint8_t { Own, Common, Other };   // its channel, everybody's, and other_
    On on_ = On::Own;             // since onMs_
    uint32_t onMs_ = 0;
    On expected_ = On::Own;       // it should be there
    On looked_ = On::Common;      // the last other one it was looked for on
    uint8_t other_ = 0;           // where it was told to go, or any of a pair's
    bool away_ = false;
    bool besideUp_ = false, besideAwaits_ = false, besideFlown_ = false, besideNear_ = false;
    unsigned lookedFrom_ = 0;     // Link::silent() at the last change
    uint32_t khz_ = pairing::khz(0);
    // moving it
    bool mayMove_ = false;
    bool telling_ = false;        // the command is on its way
    uint32_t steadyMs_ = 0;       // it answers and has nothing to do, since
    bool newly_ = false;          // in use
    uint32_t triedMs_ = 0, pauseMs_ = 0;   // the last one that failed, and how long to wait after it
    uint16_t triedBoot_ = 0;
    uint8_t betterChannel(uint32_t nowMs) const;
    void followMove(uint32_t nowMs);
    bool foundOn(uint8_t channel, uint32_t nowMs);
    void look(On on, uint32_t nowMs) { on_ = on, onMs_ = nowMs; }
    On nextLook(bool lost);
    uint32_t khzOn(On on) const { return pairing::khz(on == On::Common ? 0 : on == On::Other ? other_ : held_[use_].record.channel); }
    uint32_t choose(bool fast, bool away, bool moving, uint32_t nowMs);
    bool paired() const { return use_ < kTimers; }
    unsigned damaged() const;
    unsigned placeOf(uint32_t id) const;   // kTimers: it is not held
    unsigned placeIn(const char* form) const;   // of its id, or the one in use
    unsigned emptyPlace() const;           // kTimers: none
    Held& pending() { return held_[kPending]; }
    const pairing::Found* foundOf(uint32_t id) const;
    void follow(uint32_t nowMs);
    void followLinked(uint32_t nowMs);
    void followRole(unsigned place, const Link& link);
    void followTaking(uint32_t nowMs);
    void followForgetting(uint32_t nowMs);
    void endForgetting(const char* why);
    uint8_t ownChannel() const;
    void add(uint32_t nowMs);
    bool save(unsigned place, const Held& h);
    void use(unsigned place);
    void useNext();
    bool drop(unsigned place);
    void tellOwner(Held& h, Link& link, uint32_t nowMs);
    const char* forget(const char* form, uint32_t nowMs);
    const char* take(const char* form, uint32_t nowMs);
    const char* name(const char* form);
    const char* blink(uint32_t id, uint32_t nowMs);
    const char* act(const char* form, const char* hold, uint32_t nowMs);
};

}  // namespace base
