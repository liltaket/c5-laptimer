// Pairing: how a base station and a timer agree on the key and the net their
// sealed packets use (seal.h), over a channel where anybody can hear and send.
//
//   kTypePairFind   base -> all: room for answers, the timers heard already
//   kTypePairHere   timer -> base, after a random wait: its number, kCan...
//   kTypePairStart  base -> timer: the hash of the base station's public key
//   kTypePairKey    timer -> base: the timer's public key
//   kTypePairOpen   base -> timer: the public key the hash was of
//   kTypePairRow    timer -> base: it shows the row of colours
//   kTypePairAdd    base -> timer: keep the key; the channel from now on
//   kTypePairDone   timer -> base: kept
//   kTypePairNo     timer -> base: not now, and why
//
// Each exchange has new X25519 keys. The pair's key, its net and a row of
// four colours come from the shared secret and all that was said. Somebody in
// between has a key of their own with each end, so the two rows differ, but
// for one in kRows. They cannot try for the same row: the base station's key
// is fixed by its hash before it sees the timer's, and the timer's is sent
// before the base station's can be seen. All they have is new exchanges, so
// the timer starts one in kEveryMs at most, and shows one that is given up.
// The person compares the rows before they press Add.
//
// Add leaves neither end behind: the base station stores the pair, then
// repeats Add until the timer has stored it too and says so. The timer
// answers an Add of the pair it holds again, also after a start.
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
constexpr uint32_t kExchangeMs = 5000;     // for the base station's key after its hash
constexpr uint32_t kRowMs = 20000;         // the row on the page
constexpr uint32_t kAddMs = 40000;         // a timer waits for Add, longer than the page shows the row
constexpr unsigned kFound = 8;             // timers in one search
constexpr unsigned kAnswers = 5;           // rooms for answers after one kTypePairFind
constexpr uint32_t kAnswerMs = 130;        // one answer's, longer than it takes

// One in the row. Never red with green in one, which many cannot tell apart.
enum class Colour : uint8_t { Red, Green, Blue, White };
constexpr unsigned kColours = 4;   // in a row
constexpr unsigned kRows = 146;    // different ones: 4^4 less those with both red and green
struct Row {
    Colour at[kColours] = {};
    bool operator==(const Row& o) const {
        for (unsigned i = 0; i < kColours; ++i)
            if (at[i] != o.at[i]) return false;
        return true;
    }
};
// The n-th, n below kRows.
Row row(unsigned n);
// As JSON: ["red","blue",...].
constexpr size_t kRowText = 2 + kColours * 8 + 1;
void text(const Row& r, char (&out)[kRowText]);

// Why a timer cannot be paired now.
// Battery: its lights have no power, so it cannot show the row.
enum class No : uint8_t { None, Paired, Round, Trial, Storage, Battery };
constexpr No kLastNo = No::Battery;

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
        Abandoned,   // an exchange was given up: show that somebody tried
        Store,       // store pair() and channel(), then stored()
    };
    // A packet heard. kept: the pair this timer holds, or null; no: whether
    // it may be paired now. What to send comes from send().
    Event hear(const lorapkt::Packet& p, const seal::Pair* kept, No no, uint32_t nowMs);
    // After Event::Store: whether the pair is stored, which the base station is told.
    void stored(bool ok, uint32_t nowMs);
    // Often: an answer that is due, its size or 0. *event: Abandoned, or None.
    size_t send(uint32_t nowMs, uint8_t* out, size_t cap, Event* event);
    const Row& row() const { return result_.row; }
    const seal::Pair& pair() const { return result_.pair; }
    uint8_t channel() const { return channel_; }
    // Whether an exchange is going on or its row is to be seen.
    bool busy() const { return step_ != Step::Idle; }
    bool shown() const { return step_ == Step::Shown; }
    bool waits() const { return answerLen_; }   // an answer is still to go
    // An exchange going on is over and its key gone.
    void forget();

private:
    enum class Step : uint8_t { Idle, Keyed, Shown };
    uint32_t id_;
    seal::Random random_;
    Step step_ = Step::Idle;
    bool started_ = false;
    uint32_t startMs_ = 0;   // of the last exchange
    uint8_t hash_[32] = {}, secret_[32] = {}, public_[32] = {};
    Result result_;
    uint8_t channel_ = 0;
    uint8_t answer_[64];     // what to send at atMs_
    size_t answerLen_ = 0;
    uint32_t atMs_ = 0;
    void say(uint8_t type, const uint8_t* body, size_t n, uint32_t atMs);
    void sayTagged(uint8_t type, const uint8_t (&key)[seal::kKeyBytes], uint32_t atMs);
};

struct Found {
    uint32_t id = 0;
    No no = No::None;
    float rssi = 0;
};

class Base {
public:
    explicit Base(seal::Random random) : random_(random) {}
    ~Base() { stop(); }

    enum class State : uint8_t {
        Idle,
        Finding,
        Exchanging,
        Row,         // row() until answered with add() or stop(), kRowMs at most
        Adding,      // until the timer has it, or stop()
        Added,
        Failed,      // why()
    };
    enum class Why : uint8_t { None, Silent, Refused, Changed, Late };

    void find(uint32_t nowMs);
    void start(uint32_t id, uint32_t nowMs);
    // The rows are the same: store pair(), id() and channel as pending, then
    // this. Also after a start with a pending pair.
    void add(const seal::Pair& p, uint32_t id, uint8_t channel, uint32_t nowMs);
    void stop();   // everything given up, keys gone

    // The next packet to send, its size or 0. sendDone(): it has left.
    size_t poll(uint32_t nowMs, uint8_t* out, size_t cap);
    void sendDone(uint32_t nowMs) { sentMs_ = nowMs, left_ = true; }
    void received(const lorapkt::Packet& p, float rssi, uint32_t nowMs);
    // Where to send and listen now: while adding, by turns where unpaired
    // timers are and where the timer goes once it has the pair.
    bool onNewChannel(uint32_t nowMs) const {
        return state_ == State::Adding && (sends_ - (awaits(nowMs) ? 1 : 0)) / kAddTurns % 2;
    }

    State state() const { return state_; }
    Why why() const { return why_; }
    No refusal() const { return no_; }   // with Why::Refused
    unsigned found() const { return foundCount_; }
    const Found& at(unsigned i) const { return found_[i]; }
    uint32_t id() const { return id_; }
    const Row& row() const { return result_.row; }
    const seal::Pair& pair() const { return result_.pair; }
    uint32_t rowLeftMs(uint32_t nowMs) const {
        return state_ == State::Row && nowMs - rowMs_ < kRowMs ? kRowMs - (nowMs - rowMs_) : 0;
    }

private:
    static constexpr unsigned kAddTurns = 3;
    static constexpr uint32_t kReplyMs = 260;   // for an answer after a packet has left
    static constexpr uint32_t kLeaveMs = 1000;  // for a packet to leave, if the modem does not say
    static constexpr uint32_t kTryMs = 15000;   // for one exchange: longer than kEveryMs
    seal::Random random_;
    State state_ = State::Idle;
    Why why_ = Why::None;
    No no_ = No::None;
    Found found_[kFound];
    unsigned foundCount_ = 0;
    uint32_t id_ = 0;
    uint8_t channel_ = 0;
    bool keyed_ = false;    // the timer's key is here
    bool sending_ = false, left_ = false;   // a packet waits for its answer; it has left
    uint8_t secret_[32] = {}, public_[32] = {}, theirs_[32] = {};
    Result result_;
    uint32_t startMs_ = 0, sentMs_ = 0, waitMs_ = 0, rowMs_ = 0;
    unsigned sends_ = 0;
    // The last packet's answer may still come.
    bool awaits(uint32_t nowMs) const { return sending_ && nowMs - sentMs_ < (left_ ? 0 : kLeaveMs) + waitMs_; }
    void to(State s) { state_ = s, sending_ = false, sends_ = 0; }
    void fail(Why why);
    void wipe();
};

}  // namespace pairing
