// Pairing: how a base station and a timer agree on the key and the net their
// sealed packets use (seal.h), over a channel where anybody can hear and send.
//
//   kTypePairFind   base -> all: room for answers, the timers heard already
//   kTypePairHere   timer -> base, after a random wait: its number, whether it
//                   can be paired now and has an owner, and their name.
//                   Then, from a timer that takes guests: 0, the reason once
//                   more and the seconds until it is over, 0: not known
//   kTypePairStart  base -> timer: the hash of the base station's public key
//   kTypePairKey    timer -> base: the timer's public key
//   kTypePairOpen   base -> timer: the public key the hash was of
//   kTypePairRow    timer -> base: it shows the row of colours, for so many seconds
//   kTypePairAdd    base -> timer: keep the key; the channel from now on
//   kTypePairDone   timer -> base: kept
//   kTypePairNo     timer -> base: not now, and why
//   kTypePairCancel base -> timer: no pair after all, the row can go. Said a
//                   few times, unanswered: without it the row goes by itself
//
// Each exchange has new X25519 keys. The pair's key, its net and a row of
// four colours come from the shared secret and all that was said. Somebody in
// between has a key of their own with each end, so the two rows differ, but
// for one in kRows. They cannot try for the same row: the base station's key
// is fixed by its hash before it sees the timer's, and the timer's is sent
// before the base station's can be seen. All they have is new exchanges, so
// the timer starts one in kEveryMs at most, takes no other while it shows a
// row, and shows one that is given up. One whose row nobody can have compared
// (never opened, or called off within kTurnMs) costs kUnseenMs, longer than
// the page tries and shows its own row: they would else throw away in silence
// every row that does not fit. The person compares the rows before they press
// Add, and an Add before the row was shown once through counts for nothing.
//
// The timer cannot tell its owner from somebody else who comes first: whoever
// has it in their hands can (keeper.h).
//
// A guest (keeper.h) goes the same way, without the comparing: Add counts at
// once. Somebody in between could get no more than any guest may have.
//
// Add leaves neither end behind: the base station stores the pair, then
// repeats Add until the timer has stored it too and says so. The timer
// answers an Add of the pair it holds again, also after a start. An Add of
// that pair for another channel is nobody's: only its owner moves a pair
// (gate::kCmdMove).
//
// The packets have the header of lora_packet.h and are not sealed; older
// firmware does not know their types. No ESP-IDF here: test/test_pairing.cpp;
// the base station builds it too.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "lora_packet.h"
#include "seal.h"

namespace pairing {

constexpr uint32_t kEveryMs = 10000;       // from one exchange to the next
constexpr uint32_t kExchangeMs = 15000;    // for the base station's key after its hash: as long as that one tries
constexpr uint32_t kTurnMs = 5000;         // the lights are to show the whole row once in this time
constexpr uint32_t kUnseenMs = 90000;      // from an exchange whose row was not to be seen to the next
constexpr uint32_t kRowMs = 20000;         // the row can be compared
constexpr uint32_t kAddMoreMs = 15000;     // a timer waits for Add longer than the row is shown
constexpr unsigned kFound = 8;             // timers in one search
constexpr unsigned kAnswers = 5;           // rooms for answers after one kTypePairFind
constexpr uint32_t kAnswerMs = 190;        // one answer's, longer than it takes with the longest name
constexpr uint32_t kHereMs = 2000;         // from one answer of a timer to the next
constexpr uint32_t kHushMs = 3000;         // of an exchange, the timer answers nobody else: their base station fills the channel
constexpr uint32_t kFindMs = 30000;        // a search ends by itself: the link is silent meanwhile
constexpr uint32_t kFindOlderMs = 8000;    // at most, after it: are there timers from before pairing
constexpr unsigned kChannels = 4;          // 0: everybody's (pair_record.h)
constexpr size_t kOwnerBytes = 24;         // an owner's name, UTF-8
// A timer with an owner (keeper.h).
constexpr uint32_t kGuestGoneMs = 10 * 60 * 1000;   // a guest silent for so long is one no more

// One in the row. No green: many cannot tell it from red.
enum class Colour : uint8_t { Red, Yellow, Blue, White };
constexpr unsigned kColours = 4;   // in a row, shown one after the other
constexpr unsigned kRows = 256;
struct Row {
    Colour at[kColours] = {};
    bool operator==(const Row& o) const {
        for (unsigned i = 0; i < kColours; ++i)
            if (at[i] != o.at[i]) return false;
        return true;
    }
};
Row row(uint8_t n);
// As JSON: ["red","blue",...].
constexpr size_t kRowText = 2 + kColours * 9 + 1;
void text(const Row& r, char (&out)[kRowText]);

// An owner's name as it may be shown and stored: kOwnerBytes at most, no
// control characters, quotes, backslashes or & (it comes in a form).
bool goodName(const char* name);

// Why a timer cannot be paired now.
enum class No : uint8_t {
    None,
    Paired,   // it has an owner, who is here
    Round,
    Trial,
    Storage,
    Dark,     // its lights have no power to show the row
    Busy,     // it shows a row to another base station
    Soon,     // kUnseenMs are not over
    Own,      // its owner lets nobody else use it. Older base stations are told Paired
};
constexpr No kLastNo = No::Own;

// What a timer that takes guests says of itself beside its owner.
constexpr uint16_t kNotFlown = 0xFFFF;
struct Use {
    bool guest = false;        // somebody uses it now who is not its owner
    bool hadGuest = false;     // or has, since it started
    uint16_t flewS = kNotFlown;   // since the last pass on its owner's channels
    uint16_t net = 0;          // the guest's pair (seal::Pair): they know themselves by it
};

// What an exchange gives both ends.
struct Result {
    seal::Pair pair;
    Row row;
};

class Timer {
public:
    // id: this timer's number, the same after a start.
    Timer(uint32_t id, seal::Random random) : id_(id), random_(random) {}
    ~Timer() { forget(); }

    enum class Event : uint8_t {
        None,
        Row,         // show row()
        Abandoned,   // an exchange ended without a pair: show that somebody tried
        Store,       // store pair() and channel(), then stored()
    };
    struct Asked {   // what the timer has to say to it
        const seal::Pair* kept = nullptr;   // the pair it holds, on this channel
        uint8_t keptChannel = 0;
        bool owned = false;        // it has an owner, with this name or "": whoever comes is a guest
        const char* owner = "";
        No no = No::None;          // whether it may be paired now
        Use use;
    };
    // A packet heard. What to send comes from send().
    Event hear(const lorapkt::Packet& p, const Asked& asked, uint32_t nowMs);
    // The base station that holds this pair asks for it to be added: true, and
    // it is told that it is.
    bool confirm(const lorapkt::Packet& p, const seal::Pair& kept, uint8_t channel, uint32_t nowMs);
    // After Event::Store: whether the pair is stored, which the base station is told.
    void stored(bool ok, uint32_t nowMs);
    // Often: an answer that is due, its size or 0. *event: Abandoned, or None.
    size_t send(uint32_t nowMs, uint8_t* out, size_t cap, Event* event);
    const Row& row() const { return result_.row; }
    const seal::Pair& pair() const { return result_.pair; }
    uint8_t channel() const { return channel_; }
    // Whether an exchange is going on; how long its row is still to be seen,
    // as long as at the base station. Add may come a little later.
    bool busy() const { return step_ != Step::Idle; }
    uint32_t rowLeftMs(uint32_t nowMs) const {
        return step_ == Step::Shown && nowMs - shownMs_ < kRowMs ? kRowMs - (nowMs - shownMs_) : 0;
    }
    bool waits() const { return answerLen_; }   // an answer is still to go
    // The air is kept free for the one that asks: whoever else polls it gets
    // no answer, waits for it, and is silent meanwhile.
    bool hush(uint32_t nowMs) const { return answerLen_ || (step_ != Step::Idle && nowMs - startMs_ < kHushMs); }
    // An exchange going on is over and its key gone.
    void forget();

private:
    enum class Step : uint8_t { Idle, Keyed, Shown };
    uint32_t id_;
    seal::Random random_;
    Step step_ = Step::Idle;
    uint32_t startMs_ = 0;   // of the last exchange; the timer's own start counts as one
    uint32_t nextMs_ = kEveryMs;   // from it to the next
    uint32_t shownMs_ = 0;
    uint32_t hereMs_ = 0 - kHereMs;
    uint8_t hash_[32] = {}, secret_[32] = {}, public_[32] = {};
    Result result_;
    uint8_t channel_ = 0;
    uint8_t answer_[64];     // what to send at atMs_
    size_t answerLen_ = 0;
    uint32_t atMs_ = 0;
    No wait(uint32_t nowMs) const {   // None also for a wait the base station outlasts
        return nowMs - startMs_ < nextMs_ && nextMs_ - (nowMs - startMs_) > kEveryMs ? No::Soon : No::None;
    }
    void say(uint8_t type, const uint8_t* body, size_t n, uint32_t atMs);
    void sayTagged(uint8_t type, uint8_t what, const uint8_t (&key)[seal::kKeyBytes], uint32_t atMs);
};

struct Found {
    uint32_t id = 0;
    No no = No::None;
    bool owned = false;     // a guest's, if at all
    bool guests = false;    // it takes them: older ones do not, whoever's they are
    Use use;                // with guests
    uint8_t channel = 0;    // where it answered
    char owner[kOwnerBytes + 1] = "";   // whatever the timer says: goodName(), but not proved
    float rssi = 0;
};

class Base {
public:
    explicit Base(seal::Random random) : random_(random) {}
    ~Base() { stop(); }

    enum class State : uint8_t {
        Idle,        // after a search with what it found
        Finding,     // kFindMs + kFindOlderMs at most
        Exchanging,
        Row,         // row() until answered with add() or stop(), or its time is over
        Adding,      // until the timer has it, or stop()
        Added,
        Failed,      // why()
    };
    enum class Why : uint8_t { None, Silent, Refused, Changed, Late };

    // on: asks once on that one of the pairs' channels, for timers that have an
    // owner: two seconds. What the search before found is gone.
    void find(uint32_t nowMs, uint8_t on = 0);
    // on: the channel where it answers, 0 without an owner, else where it was found.
    void start(uint32_t id, uint8_t on, uint32_t nowMs);
    // The rows are the same: store pair(), id() and channel as pending, then
    // this. False, and nothing done, unless the row is still there.
    bool add(uint8_t channel, uint32_t nowMs);
    // Goes on with a pending pair: the timer may have it or not.
    void resume(const seal::Pair& p, uint32_t id, uint8_t channel, uint32_t nowMs);
    void stop();   // everything given up, keys gone

    // The next packet to send, its size or 0. sendDone(): it has left.
    size_t poll(uint32_t nowMs, uint8_t* out, size_t cap);
    void sendDone(uint32_t nowMs) { sentMs_ = nowMs, left_ = true; }
    void received(const lorapkt::Packet& p, float rssi, uint32_t nowMs);
    // Somebody else's packet, which may be sealed.
    void overheard(uint32_t nowMs);
    // The timer is still being told that the last exchange is given up.
    bool leaving() const { return leaving_; }
    // Where to send and listen now, as channels go (pair_record.h). Unpaired
    // timers are on 0. A search takes the pairs' own by turns with it, for
    // timers that have an owner; an exchange stays where the timer is, and Add
    // also takes the new one, where the timer goes once it has the pair.
    uint8_t channel(uint32_t nowMs) const;

    State state() const { return state_; }
    Why why() const { return why_; }
    No refusal() const { return no_; }   // with Why::Refused
    unsigned found() const { return foundCount_; }
    const Found& at(unsigned i) const { return found_[i]; }
    // The last search may have heard a timer with firmware from before pairing:
    // one does not know a search, but answers a poll. A guess: it may be missed,
    // or the answers were for somebody else.
    bool older() const { return older_ >= kOlderTimes; }
    uint32_t id() const { return id_; }
    const Row& row() const { return result_.row; }
    const seal::Pair& pair() const { return result_.pair; }
    // How long the timer has shown its row. It has for longer if its first
    // answer was lost: this end does not hear of that.
    uint32_t rowAgeMs(uint32_t nowMs) const { return state_ == State::Row ? nowMs - rowMs_ : 0; }
    uint32_t rowLeftMs(uint32_t nowMs) const {
        return state_ == State::Row && nowMs - rowMs_ < rowForMs_ ? rowForMs_ - (nowMs - rowMs_) : 0;
    }

private:
    static constexpr unsigned kAddTurns = 3;
    static constexpr uint32_t kReplyMs = 260;   // for an answer after a packet has left
    // On a channel that a base station and its timer fill, a packet meets one
    // of theirs. That one gets no answer then and waits for it, so the same
    // again so soon finds the air free. A search does so only where somebody
    // is, and any other question after the longest answer to the first.
    static constexpr uint32_t kTwiceMs = 100, kAnswerIsMs = 230;
    static constexpr uint32_t kYieldMs = 800;    // longer than kReplyMs with its spread
    static constexpr uint32_t kLeaveMs = 1000;  // for a packet to leave, if the modem does not say
    static constexpr unsigned kCancels = 3;
    // Older timers are asked for after the search: it has no time to spare for
    // it. One answer may have been to another base station near.
    static constexpr unsigned kOlderAsks = 6, kOlderTimes = 2;
    static constexpr uint32_t kCancelMs = 20;   // from one to the next
    static constexpr uint32_t kTryMs = kExchangeMs;   // for one exchange
    static_assert(kTryMs > kEveryMs && kUnseenMs >= kTryMs + kRowMs + kExchangeMs);
    seal::Random random_;
    State state_ = State::Idle;
    Why why_ = Why::None;
    No no_ = No::None;
    Found found_[kFound];
    unsigned foundCount_ = 0, older_ = 0, olderAsks_ = 0;
    bool asksOlder_ = false;   // the packet sent last
    uint32_t id_ = 0;
    uint8_t on_ = 0;        // the exchange, or a search there only
    uint8_t channel_ = 0;   // the pair, once it is made
    bool keyed_ = false;    // the timer's key is here
    bool yielded_ = false;  // to another one that asks for it
    bool sending_ = false, left_ = false;   // a packet waits for its answer; it has left
    uint8_t secret_[32] = {}, public_[32] = {}, theirs_[32] = {};
    Result result_;
    uint32_t startMs_ = 0, sentMs_ = 0, waitMs_ = 0, rowMs_ = 0, rowForMs_ = 0;
    unsigned sends_ = 0;
    uint8_t busy_ = 0;      // channels somebody else was heard on, a bit each
    bool twice_ = false;    // the next one is the second of two
    bool second_ = false;   // the last one was, or two follow it
    uint8_t at_ = 0;        // the channel the last one went out on
    uint8_t cancel_[12];    // what to say kCancels times
    unsigned cancels_ = 0;
    bool leaving_ = false;
    // The last packet's answer may still come.
    bool awaits(uint32_t nowMs) const { return sending_ && nowMs - sentMs_ < (left_ ? 0 : kLeaveMs) + waitMs_; }
    void sent(uint32_t nowMs, uint32_t waitMs, bool again = false);   // a packet, whose answer may take so long
    void to(State s) { state_ = s, sending_ = asksOlder_ = false, sends_ = 0, twice_ = yielded_ = false; }
    bool twice(uint8_t on) const { return !twice_ && (state_ != State::Finding || busy_ >> on & 1); }
    void fail(Why why);
    void leave();
    void adding();
    uint32_t spread();   // ms, by chance
    void wipe();
};

}  // namespace pairing
