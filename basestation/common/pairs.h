// The base station's side of being paired: the timers it holds, making a pair
// with a new one (firmware/src/pairing.h), and the channel its radio is on.
//
// It holds kTimers at most and follows one of them, the one in use. Most are
// its own. While one of them has a guest (keeper.h) it is only told who that
// is, until it takes the timer back: do=take or do=stop.
//
// A friend's is one this base station is the guest of. It is asked for without
// colours, whether its owner is there or not, held in memory only, and gone
// when somebody else has it: its owner, or the next guest. So it is when it has
// been silent for as long as the timer waits for a guest, or this one starts
// again. Which of them are near is looked for by itself while somebody wants to
// know (around) and no timer held here answers: a search makes the link silent.
// They are remembered for kNearMs. A friend's that has fallen silent is looked
// for too, as nobody tells this one when the timer has started again or has
// another guest.
//
// This one can keep to its own timers (do=only): they are told to let nobody
// else use them, one that has a guest is taken back, and no friends' are
// looked for.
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
//          "step":"idle|finding|exchanging|row|adding|added|joining|stopping|forgetting|failed",
//          "step_id":"1A2B3C4D" or null,"why":null or a text,
//          "timers":[{"id":"1A2B3C4D","name":"Back field","use":true,"mine":true,"owner":"","only_own":null,"owner_seats":null,
//                     "guest":null or {"by":"Alex","round":false,"age_s":3,"back":false,"off":[5800]}}],
//          "found":[{"id":"1A2B3C4D","rssi":-60,"state":"free|mine|alone|busy","no":null or a text,"owner":""}],
//          "older":false,"row":["red","blue","white","blue"] or null,"row_ms":4210,"left_s":15,
//          "aside":null or {"id":"1A2B3C4D","left_s":300},"only_own":false}
//         row_ms: how long the timer has shown its row, for a page that blinks in
//         step with it (kRowLeadMs in signals.h), 0 without one;
//         older: there may be a timer near with firmware from before pairing, which
//         this one does not reach while it has a pair. A guess: one may be missed,
//         or somebody else's answer taken for it;
//         state, id, khz: of the one in use; damaged: nothing is sent, as the
//         one in use cannot be read; "damaged":N so many cannot;
//         step_id: the timer the step is about;
//         owner: this base station's; a timer's owner: a friend's one's;
//         name: given here, for this end only; guest: as the timer last said, age_s
//         ago; back: it has been asked for; off: the channels of the owner's that
//         are not on meanwhile, null: not known; owner_seats: of a friend's, a
//         bit for each seat that is its owner's, null until it has said so;
//         only_own: whether that timer keeps to its owner, null: it has not said.
//         pending: a timer that may have
//         been added; a found one's state: without an owner, held here already,
//         do=guest may have it, or not now
//         aside: the timer that waits, see do=aside. Meanwhile none is in use, and
//         state, id and khz say so; left_s: until it is in use again by itself
//   POST  only the computer with the cable reaches this:
//         do=find                  look for timers, kFindMs long; one that is
//                                  in use with its own base station may be missed
//         do=blink&id=1A2B3C4D     that one, which has no owner, shows a row of colours, and so does the page.
//                                  Not one that is held here, nor with one pending: forget that or give it up first
//         do=add                   the rows are the same; or asks the pending one again
//         do=guest&id=             use a friend's, now: "joining", then it is in use
//         do=cancel                nothing of it, nor of do=stop; &alone=1: also
//                                  gives up a pending pair
//         do=use&id=               follow that one
//         do=aside                 the one in use waits, still held, and the link is on everybody's
//                                  channel: for a timer with firmware from before pairing, to
//                                  update it. Until that is done, another one is in use, kAsideMs
//                                  without an update or a pairing, or a start of this one
//         do=take[&id=]            takes that one back from its guest: kStopMs at most, or once their round
//                                  is over, and then it says "back". It is the one in use, as without id
//         do=stop[&id=]            the same, and ends their round
//         do=only&on=1             keeps to its own timers, 0: does not. Stored here, and at each of them
//         do=forget[&id=]          both ends forget the pair; a friend's is theirs again, whether it answers or not. One that is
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
    // The record, where it was told to go, room for a name from before this,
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
        virtual bool loadOnlyOwn() = 0;
        virtual bool saveOnlyOwn(bool on) = 0;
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
    Pairs(Link& link, seal::Random random, Keep& keep) : link_(link), random_(random), keep_(keep), exchange_(random), around_(random) {}

    // Once, at the start: with what is stored.
    void begin(uint32_t nowMs);

    // Pairing has the radio: the link sends nothing.
    bool active() const { return busy() || around_.state() == State::Finding; }
    // The same for whoever is at the page, who has asked for it.
    bool busy() const;
    // A timer is being forgotten, maybe not the one in use: it has the link
    // meanwhile, and would get what is meant for the other.
    bool forgetting() const { return forgetting_; }
    // The timer in use is being taken back from its guest.
    bool stopping() const { return stopping_; }
    // The id of the one in use, 0: none.
    uint32_t inUse() const { return paired() ? held_[use_].record.id : 0; }
    // A timer that is held, by its place; false: there is none.
    struct Timer {
        uint32_t id = 0;
        const char* name = "";
        const seal::Pair* pair = nullptr;   // never in an answer
        uint8_t channel = 0;
        bool use = false;
        bool mine = true;
        const char* owner = "";             // a friend's
        const Link::Guest* guest = nullptr;
        bool back = false;                  // that one has been asked for
        int ownerSeats = -1;                // Link::ownerSeats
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

    // ,"others":[{"id":"1A2B3C4D","owner":"Kim","alone":true,"why":null,"guest":false,"flew_s":61,"rssi":-70,"age_s":5}],
    //  "back":null or {"id":"1A2B3C4D","owner":"Kim","why":"taken"}
    // for GET /api/timers (crew.h): friends' timers near that are not held here,
    // whether one can be used now (alone) or why not, whether somebody uses it who
    // is not its owner, and when somebody last flew on its owner's channels, null:
    // not known; and one that was held here, for kToldMs from when it was gone, or until
    // a friend's is held again.
    // Who asks wants to go on knowing.
    //  why not: a "round" is on, an "update", its owner keeps it to themselves
    //  ("own"), or it is "old": its firmware knows no guests.
    //  why gone: its owner has "taken" it back, somebody "other" has it, it has
    //  had a "restart", or was "silent" for too long.
    void around(TextOut& j, uint32_t nowMs);
    // "guest":...,"owner_seats":... of a timer, as in /api/pair.
    static void guestOf(TextOut& j, const Timer& t, uint32_t nowMs);

    // hold: why there is no pairing now (an
    // update), or null.
    int api(const char* method, const char* form, const char* hold, uint32_t nowMs, char* out, size_t cap, size_t* len);

private:
    using State = pairing::Base::State;
    static constexpr uint32_t kAddForMs = 30000;  // for the timer to confirm
    static constexpr uint32_t kStopMs = 60000;    // for one with a guest to listen here
    static constexpr uint32_t kNearMs = 2 * 60000;   // a friend's that was found is remembered
    static constexpr uint32_t kLookEveryMs = 10000, kLookAfterMs = 5000;   // from one look around to the next, and once none has answered for so long
    static constexpr uint32_t kWantedMs = 60000;  // after the last question
    static constexpr uint32_t kToldMs = 60000;    // that a friend's is gone
    // A friend's that has not answered for so long is looked for, in so many
    // looks in a row and then one each kWantedMs. The timer says who its guest is.
    static constexpr uint32_t kFriendLostMs = 15000;
    static constexpr unsigned kLostFriendLooks = 2 * (pairing::kChannels - 1);
    // One that says for so long that it has a guest without a round is from before
    // they left by themselves, and has to be told.
    static constexpr uint32_t kOlderMs = 15000;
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
    static constexpr unsigned kGuestBeside = 10;  // one that has a guest, while another timer held here answers
    static constexpr unsigned kStopPolls = 20;    // one that has a guest listens where it should be for a moment only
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
        bool mine = true;     // else a friend's: never stored
        bool heard = false;   // since this one started, the last time at heardMs
        bool met = false;     // it has answered since it is held
        uint32_t heardMs = 0;
        uint8_t to = 0;   // the channel it was told to go to, or is about to be: it may be there. 0: none
        pairing::Record record;
        char owner[pairing::kOwnerBytes + 1] = "";   // a friend's one's
        char name[pairing::kOwnerBytes + 1] = "";
        Link::Guest guest;    // of its own, as it last said
        uint32_t idleMs = 0;  // since then without a round there
        Link::Take take = Link::Take::No;   // its guest's time is to end
        int8_t onlyOwn = -1;  // as it said; -1: it has not
        uint32_t onlyMs = 0;  // told it, at
        bool onlySent = false;
        uint8_t on = 0;       // a friend's: where it was found
        int ownerSeats = -1;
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
    bool stopping_ = false;       // and so, since stopMs_
    uint32_t stopMs_ = 0;
    uint32_t stepId_ = 0;         // the timer the last step is about
    // friends' timers
    bool joining_ = false;        // one is asked for, and pending until it has said yes. Never stored
    uint8_t joinOn_ = 0;          // and answers there
    unsigned lostLooks_ = 0;      // in a row, for one that is silent
    uint32_t before_ = 0;         // its own that was in use before a friend's
    unsigned noted_ = 0;          // of those exchange_ found
    pairing::Base around_;        // looks for them, from aroundMs_ on
    uint8_t lookOn_ = 0;
    bool looks_ = false;          // and what it found is still to be read
    uint32_t aroundMs_ = 0, answeredMs_ = 0;   // the last answer of any held here, or that one was added
    uint32_t wantedMs_ = 0;
    bool wants_ = false, updates_ = false;     // somebody asks; an update runs
    struct Near {
        uint32_t id = 0;          // 0: none
        uint32_t atMs = 0;
        pairing::Found is;
        bool alone() const;
    } near_[pairing::kFound];
    struct {
        uint32_t id = 0, atMs = 0;
        const char* why = "";
        char owner[pairing::kOwnerBytes + 1] = "";
    } gone_;                      // a friend's
    bool onlyOwn_ = false;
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
    bool followRole(unsigned place, Link& link, uint32_t nowMs);
    void followStopping(uint32_t nowMs);
    void followFriends(uint32_t nowMs);
    void lookAround(uint32_t nowMs);
    void note(const pairing::Found& f, uint32_t nowMs);
    const Near* nearOf(uint32_t id, uint32_t nowMs) const;
    void gone(unsigned place, const char* why, const char* owner, uint32_t nowMs);
    unsigned lostFriend(uint32_t nowMs) const;   // kTimers: none
    void tellOnlyOwn(Held& h, Link& link, uint32_t nowMs);
    void followForgetting(uint32_t nowMs);
    void endForgetting(const char* why);
    uint8_t ownChannel() const;
    void add(uint32_t nowMs);
    void join(uint32_t nowMs);
    bool save(unsigned place, const Held& h);
    void use(unsigned place);
    void useNext();
    bool drop(unsigned place);
    void tellOwner(Held& h, Link& link, uint32_t nowMs);
    const char* forget(const char* form, uint32_t nowMs);
    const char* take(const char* form, Link::Take how, uint32_t nowMs);
    const char* visit(uint32_t id, uint32_t nowMs);
    const char* name(const char* form);
    const char* blink(uint32_t id, uint32_t nowMs);
    const char* act(const char* form, const char* hold, uint32_t nowMs);
};

}  // namespace base
