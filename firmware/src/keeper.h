// Whose this timer is: the pairs it holds, the sealing of its packets
// (seal.h), the exchange that makes a new pair (pairing.h) and the channel it
// is on. lora.cpp gives it every packet and sends what it says.
//
//   no owner    any base station's packets, unsealed, on channel 0. The first
//               to be paired with it becomes its owner
//   owned       its owner's base station only, sealed, on that pair's channel
//   a guest     somebody else's base station as well: it hears the guest's,
//               the same way, and its owner's for a moment now and then
//   damaged     the owner's pair cannot be read: hears nobody
//
// The timer is whose who asked last, never during a round: anybody may be its
// guest, whether its owner is there or not, and the next one after that. Its
// owner can say that nobody may (setOnlyOwn), which is stored. A guest is
// paired with as an owner is, but the rows need not be compared, and nothing
// of theirs is stored: a start ends it. So does the guest's own silence, and
// the owner who asks for it back, once no round runs and the guest has its
// passes (timer_end.cpp). An owner's base station that is only there does not.
//
// An owner ends when its base station says so, sealed, or on the timer's own
// page, which takes its cable.
//
// On channel 0 also for updates: update mode, and a new image until it is
// kept.
//
// No ESP-IDF here: test/test_keeper.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "pair_record.h"
#include "pairing.h"
#include "seal.h"

namespace pairing {

// Once the owner has asked for it: so long for the guest to get its last
// passes, and at least so long, for the round they were in.
constexpr uint32_t kBackMs = 10000, kBackLeastMs = 3000;
constexpr uint32_t kMeetMs = 40000;           // for a new guest's first packet: longer than theirs asks whether it is added (pairs.h)
constexpr uint32_t kWasMs = 30000;            // a guest is told for so long that it is not theirs any more
constexpr uint32_t kTriedMs = 10000;     // how long an exchange given up is shown
// Without a good packet for so long the session ends: whatever it missed,
// recorded by somebody, is worth nothing then. Longer than an idle link's
// polls, a few of them lost.
constexpr uint32_t kSessionMs = 10000;
// A pair its own base station ends is gone from the storage at once, but
// still seals for so long: the reply that says so, and the same again if that
// one is lost. Longer than a command is sent for (base_link.h: kCmdExpireMs).
constexpr uint32_t kLeaveMs = 7000;
// With a guest it listens on its owner's channel so often and so long: longer
// than two packets of a base station that calls without a pause. The first
// hello of its owner's heard there is worth kCallMoreMs, for the poll after it.
// With that one answered it is back at the guest's.
constexpr uint32_t kCallEveryMs = 10000;
constexpr uint32_t kCallMs = 800;
constexpr uint32_t kCallMoreMs = 1000;

class Store {   // of its owner's pair
public:
    virtual ~Store() = default;
    virtual bool save(const uint8_t* record, size_t n) = 0;   // with no name: that of the one before is not theirs
    virtual bool saveName(const char* name) = 0;
    virtual bool move(const uint8_t* record, size_t n) = 0;   // who stays, with their name
    virtual bool saveOnlyOwn(bool on) = 0;
    virtual bool erase() = 0;   // all of theirs
};

class Keeper {
public:
    enum class Is : uint8_t { Unowned, Owned, Damaged };
    // What the lights should show.
    enum class Look : uint8_t { None, Row, Tried };
    enum class Got : uint8_t {
        Nothing,
        Packet,   // for the link and the update: out, *m
        Send,     // out goes back at once, as it is
        Call,     // the owner's, while there is a guest: out, *m
        Was,      // the last guest's, whose timer it was until somebody took it: out, *m
    };
    // What is stored of its owner. n = 0: nothing.
    struct Stored {
        const uint8_t* record = nullptr;
        size_t n = 0;
        const char* name = "";
        bool onlyOwn = false;
    };

    Keeper(uint32_t id, uint16_t linkNet, seal::Random random, Store& store)
        : id_(id), random_(random), store_(store), holders_{Holder(linkNet), Holder(linkNet), Holder(linkNet)}, exchange_(id, random) {}

    void begin(const Stored& owner);

    struct Now {   // of the rest of the timer
        No no = No::None;           // what speaks against a new pair, apart from an owner
        bool updating = false;      // in update mode
        uint16_t flewS = kNotFlown;    // Use::flewS
    };
    Got open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, const Now& now, uint32_t nowMs);
    // A reply or an ack for the air, to the one opened last: its size, or 0.
    size_t close(const uint8_t* in, size_t n, uint8_t* out, size_t cap);
    // Often: a packet of the exchange that is due, its size or 0.
    size_t send(uint32_t nowMs, uint8_t* out, size_t cap);
    // An answer is still to go, on the channel its question came on.
    bool waits() const { return exchange_.waits(); }
    // Nobody else is answered meanwhile (Timer::hush).
    bool hush(uint32_t nowMs) const { return exchange_.hush(nowMs); }
    // The channel to be on unless waits(); updating: in update mode, or the
    // image is on trial.
    uint8_t channel(bool updating, uint32_t nowMs);

    // From the timer's own page: whoever has it, or one that cannot be read,
    // and with them a guest. False if the storage does not take it.
    bool remove();

    // By the base station it follows, over that pair's own packets.
    // Its pair ends: false if the storage does not take it, and then all is as
    // it was. After it the pair is only there to say so, for kLeaveMs.
    bool leave(uint32_t nowMs);
    bool setName(const char* name);
    // The owner's pair is on that channel from now on. False if there is no
    // such owner or channel, or the storage does not take it.
    bool move(uint8_t channel);

    // Nobody but its owner may use it. A guest who does goes on. False as in move().
    bool setOnlyOwn(bool on);
    bool onlyOwn() const { return onlyOwn_; }

    // Its owner takes it back (Got::Call): the guest's time ends now, after
    // its last passes.
    void ownerBack(uint32_t nowMs) {
        if (guest_ && !back_) back_ = true, backMs_ = nowMs;
    }
    bool back() const { return back_; }
    bool backFor(uint32_t ms, uint32_t nowMs) const { return back_ && nowMs - backMs_ >= ms; }
    // The guest's time is over, whatever it still waits for.
    bool guestOver(uint32_t nowMs) const { return guest_ && (gone_ || (back_ && nowMs - backMs_ >= kBackMs)); }
    void endGuest(uint32_t nowMs) {
        if (back_) keepWas(false, nowMs);
        if (guest_) drop();
    }
    // Got::Was: another guest has it, else its owner.
    bool wasOther() const { return wasOther_; }

    Is is() const { return is_; }
    bool guest() const { return guest_; }
    bool paired() const { return is_ == Is::Owned; }   // it follows no others
    uint32_t id() const { return id_; }
    const char* owner() const { return holders_[0].name; }
    const char* guestName() const { return holders_[1].name; }
    // Why somebody else may not use it now. None: they may, or it has no owner.
    No against(const Now& now) const;
    unsigned made() const { return made_; }   // pairs since the start: the page sees that one came
    Look look(uint32_t nowMs) const;
    const Row& row() const { return exchange_.row(); }
    uint32_t rowLeftMs(uint32_t nowMs) const { return exchange_.rowLeftMs(nowMs); }

private:
    struct Holder {
        explicit Holder(uint16_t linkNet) : sealed(linkNet) {}
        seal::Timer sealed;
        Record record;
        char name[kOwnerBytes + 1] = "";
        uint32_t heardMs = 0;   // the last good packet of the session
        void clear();
        Got open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, bool updating, uint32_t nowMs);
    };
    uint32_t id_;
    seal::Random random_;
    Store& store_;
    Holder holders_[3];   // its owner, a guest, and the one before for kWasMs
    Timer exchange_;
    Is is_ = Is::Unowned;
    bool guest_ = false, tried_ = false, leaving_ = false;
    bool back_ = false;       // since backMs_: the owner, while there is a guest
    bool gone_ = false;       // the guest, silent for kGuestGoneMs, or kMeetMs until met_: the clock comes round after 49 days
    bool met_ = false;
    bool onlyOwn_ = false, hadGuest_ = false;
    bool was_ = false;        // since wasMs_: a guest whose place another took, or its owner
    bool wasOther_ = false;
    uint8_t from_ = 0;        // whose packet was opened last, of holders_
    uint32_t backMs_ = 0, wasMs_ = 0, triedMs_ = 0, leaveMs_ = 0;
    // Listening for the owner since, and for so long. First thing after a
    // start: a guest who starts it again and again could else keep them away.
    uint32_t callMs_ = 0 - kCallEveryMs, callForMs_ = 0;
    unsigned made_ = 0;
    Holder& user() { return holders_[guest_]; }
    void forgetWas() { if (was_) was_ = false, holders_[2].clear(); }
    const Holder& user() const { return holders_[guest_]; }
    void hold(bool guest, const Record& r, uint32_t nowMs);
    void keepWas(bool other, uint32_t nowMs) { holders_[2] = holders_[1], was_ = true, wasOther_ = other, wasMs_ = nowMs; }
    // To an owner's base station from before guests: its timer's page offers
    // nothing any more that it should ask them to press.
    uint8_t saysOwner() const { return seal::kKept | seal::kCanOnlyOwn | (onlyOwn_ ? seal::kOnlyOwn : 0); }
    void drop();
    void pairing(const lorapkt::Packet& p, const Now& now, uint32_t nowMs);
};

}  // namespace pairing
