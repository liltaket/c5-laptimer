// Whose this timer is: the pairs it holds, the sealing of its packets
// (seal.h), the exchange that makes a new pair (pairing.h) and the channel it
// is on. lora.cpp gives it every packet and sends what it says.
//
//   no owner    any base station's packets, unsealed, on channel 0. The first
//               to be paired with it becomes its owner
//   owned       its owner's base station only, sealed, on that pair's channel
//   lent        paired with another one since: it hears the borrower's
//               instead, the same way, and its owner's for a moment now and
//               then, only to say who has it or to be taken back
//   damaged     the owner's pair cannot be read: hears nobody but a borrower
//
// A radio alone takes nothing from an owner. Whoever has the timer's cable
// decides who may borrow it: its page opens it for one pairing, and the new
// borrower takes the place of the one before. A loan ends when the owner
// takes the timer back or the borrower gives it back, not by a restart.
//
// An owner ends when its base station says so, sealed. The timer's page can
// also remove one until it has been told to keep them: whoever pairs first
// may have been the wrong one.
//
// On channel 0 also while it is open for a pairing, which is made there, and
// for updates: update mode, and a new image until it is kept.
//
// No ESP-IDF here: test/test_keeper.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "pair_record.h"
#include "pairing.h"
#include "seal.h"

namespace pairing {

constexpr uint32_t kOpenMs = 10 * 60 * 1000;   // the page opens the timer for so long
constexpr uint32_t kTriedMs = 10000;     // how long an exchange given up is shown
// Without a good packet for so long the session ends: whatever it missed,
// recorded by somebody, is worth nothing then. Longer than an idle link's
// polls, a few of them lost.
constexpr uint32_t kSessionMs = 10000;
// A pair its own base station ends is gone from the storage at once, but
// still seals for so long: the reply that says so, and the same again if that
// one is lost. Longer than a command is sent for (base_link.h: kCmdExpireMs).
constexpr uint32_t kLeaveMs = 7000;
// A lent timer listens on its owner's channel so often and so long: longer
// than two packets of a base station that calls without a pause. The first
// hello of its owner's heard there is worth kCallMoreMs, for the poll after it.
// With that one answered it is back at the borrower's.
constexpr uint32_t kCallEveryMs = 10000;
constexpr uint32_t kCallMs = 800;
constexpr uint32_t kCallMoreMs = 1000;

enum class Slot : uint8_t { Owner, Borrower };
constexpr unsigned kSlots = 2;

class Store {
public:
    virtual ~Store() = default;
    // With no name and, an owner's, not kept: those of the one before are not theirs.
    virtual bool save(Slot slot, const uint8_t* record, size_t n) = 0;
    virtual bool saveName(Slot slot, const char* name) = 0;
    virtual bool keep() = 0;   // the owner, from now on
    virtual bool move(const uint8_t* record, size_t n) = 0;   // the owner's, who stays: with their name, and kept
    virtual bool erase(Slot slot) = 0;   // all of theirs
};

class Keeper {
public:
    enum class Is : uint8_t { Unowned, Owned, Damaged };
    // What the lights should show.
    enum class Look : uint8_t { None, Open, Row, Tried };
    enum class Got : uint8_t {
        Nothing,
        Packet,   // for the link and the update: out, *m
        Send,     // out goes back at once, as it is
        Call,     // the owner's, while the timer is lent: out, *m
    };
    // What is stored of one. n = 0: nothing.
    struct Stored {
        const uint8_t* record = nullptr;
        size_t n = 0;
        const char* name = "";
        bool kept = false;   // the owner
    };

    Keeper(uint32_t id, uint16_t linkNet, seal::Random random, Store& store)
        : id_(id), random_(random), store_(store), holders_{Holder(linkNet), Holder(linkNet)}, exchange_(id, random) {}

    void begin(const Stored& owner, const Stored& borrower);

    // no: what speaks against a new pair now, apart from an owner. updating:
    // in update mode.
    Got open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, No no, bool updating, uint32_t nowMs);
    // A reply or an ack for the air, to the one opened last: its size, or 0.
    size_t close(const uint8_t* in, size_t n, uint8_t* out, size_t cap);
    // Often: a packet of the exchange that is due, its size or 0.
    size_t send(uint32_t nowMs, uint8_t* out, size_t cap);
    // An answer is still to go, on the channel its question came on.
    bool waits() const { return exchange_.waits(); }
    // The channel to be on unless waits(); updating: in update mode, or the
    // image is on trial.
    uint8_t channel(bool updating, uint32_t nowMs);

    // From the timer's own page. Open: one pairing may follow, whoever has the
    // timer; the page shows the row too, so the lights need no power.
    void openUp(uint32_t nowMs) { open_ = true, openMs_ = nowMs, exchange_.anew(nowMs); }
    void shut() { open_ = false; }
    // Its owner stays: the page can no longer remove them. False if the
    // storage does not take it, or there is none.
    bool keep();
    bool kept() const { return kept_; }
    // Whoever has it, an owner not kept or one that cannot be read, and with
    // them a borrower. False if the storage does not take it.
    bool mayRemove() const { return is_ == Is::Damaged || (is_ == Is::Owned && !kept_); }
    bool remove();

    // By the base station it follows, over that pair's own packets.
    // Its pair ends: false if the storage does not take it, and then all is as
    // it was. After it the pair is only there to say so, for kLeaveMs.
    bool leave(uint32_t nowMs);
    bool setName(const char* name);
    // The owner's pair is on that channel from now on. False if there is no
    // such owner or channel, or the storage does not take it.
    bool move(uint8_t channel);
    // By the owner's, while it is lent: from now on it is theirs again. False
    // if the storage does not take it.
    bool takeBack();

    Is is() const { return is_; }
    bool lent() const { return lent_; }
    bool paired() const { return lent_ || is_ == Is::Owned; }   // it follows one base station only
    uint32_t id() const { return id_; }
    const char* owner() const { return holders_[0].name; }
    const char* borrower() const { return holders_[1].name; }
    uint32_t openLeftMs(uint32_t nowMs) const { return left(open_, openMs_, kOpenMs, nowMs); }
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
    static uint32_t left(bool on, uint32_t fromMs, uint32_t forMs, uint32_t nowMs) {
        return on && nowMs - fromMs < forMs ? forMs - (nowMs - fromMs) : 0;
    }
    uint32_t id_;
    seal::Random random_;
    Store& store_;
    Holder holders_[kSlots];   // by Slot
    Timer exchange_;
    Is is_ = Is::Unowned;
    bool lent_ = false, kept_ = false;
    bool open_ = false, tried_ = false, leaving_ = false;
    bool toOwner_ = false;   // the packet opened last was the owner's, while lent
    uint32_t openMs_ = 0, triedMs_ = 0, leaveMs_ = 0;
    // Listening for the owner since, and for so long. First thing after a
    // start: a borrower who starts it again and again could else keep them away.
    uint32_t callMs_ = 0 - kCallEveryMs, callForMs_ = 0;
    unsigned made_ = 0;
    Holder& user() { return holders_[lent_]; }
    void hold(Slot slot, const Record& r);
    void drop();
    void pairing(const lorapkt::Packet& p, No no, uint32_t nowMs);
};

}  // namespace pairing
