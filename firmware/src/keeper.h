// Whose this timer is: the pairs it holds, the sealing of its packets
// (seal.h), the exchange that makes a new pair (pairing.h) and the channel it
// is on. lora.cpp gives it every packet and sends what it says.
//
//   no owner    any base station's packets, unsealed, on channel 0. The first
//               to be paired with it becomes its owner
//   owned       its owner's base station only, sealed, on that pair's channel
//   a guest     somebody else's base station as well, for as long as the
//               owner's is away: it hears the guest's, the same way, and its
//               owner's for a moment now and then
//   damaged     the owner's pair cannot be read: hears nobody
//
// It is left alone, and may have a guest, when no good packet of its owner's
// has come for kAloneMs and nobody has passed on the owner's channels for
// kQuietMs. A guest is paired with as an owner is, but the rows need not be
// compared, and nothing of theirs is stored: a start ends it. So does the
// owner, who has it back as soon as no round of the guest's runs and the
// guest has its passes (timer_end.cpp), and the guest's own silence. While
// a guest is heard nobody else gets the timer but its owner.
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

constexpr uint32_t kQuietMs = 10 * 60 * 1000;  // since the last pass on its owner's channels: a computer that sleeps must not give it away in the air
constexpr uint32_t kBackMs = 10000;            // for the guest to get its last passes, once the owner is back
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
    };
    // What is stored of its owner. n = 0: nothing.
    struct Stored {
        const uint8_t* record = nullptr;
        size_t n = 0;
        const char* name = "";
    };

    Keeper(uint32_t id, uint16_t linkNet, seal::Random random, Store& store)
        : id_(id), random_(random), store_(store), holders_{Holder(linkNet), Holder(linkNet)}, exchange_(id, random) {}

    void begin(const Stored& owner);

    struct Now {   // of the rest of the timer
        No no = No::None;           // what speaks against a new pair, apart from an owner
        bool updating = false;      // in update mode
        uint32_t quietMs = kQuietMs;   // since the last pass on its owner's channels
    };
    Got open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, const Now& now, uint32_t nowMs);
    // A reply or an ack for the air, to the one opened last: its size, or 0.
    size_t close(const uint8_t* in, size_t n, uint8_t* out, size_t cap);
    // Often: a packet of the exchange that is due, its size or 0.
    size_t send(uint32_t nowMs, uint8_t* out, size_t cap);
    // An answer is still to go, on the channel its question came on.
    bool waits() const { return exchange_.waits(); }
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

    // Its owner is back, as a packet of theirs has shown (Got::Call): the
    // guest's time ends now, after its last passes.
    void ownerBack(uint32_t nowMs) {
        if (guest_ && !back_) back_ = true, backMs_ = nowMs;
    }
    bool back() const { return back_; }
    // The guest's time is over, whatever it still waits for.
    bool guestOver(uint32_t nowMs) const { return guest_ && (gone_[1] || (back_ && nowMs - backMs_ >= kBackMs)); }
    void endGuest() {
        if (guest_) drop();
    }

    Is is() const { return is_; }
    bool guest() const { return guest_; }
    bool paired() const { return is_ == Is::Owned; }   // it follows no others
    uint32_t id() const { return id_; }
    const char* owner() const { return holders_[0].name; }
    const char* guestName() const { return holders_[1].name; }
    // Why somebody else may not use it now, and in how long they may if nothing
    // happens, 0: not known. None: they may, or it has no owner.
    No against(const Now& now, uint32_t* waitMs) const;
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
    Holder holders_[2];   // its owner, a guest
    Timer exchange_;
    Is is_ = Is::Unowned;
    bool guest_ = false, tried_ = false, leaving_ = false;
    bool back_ = false;       // since backMs_: the owner, while there is a guest
    bool alone_[2] = {}, gone_[2] = {};   // silent for kAloneMs and kGuestGoneMs, by holders_: the clock comes round after 49 days
    bool toOwner_ = false;    // the packet opened last was the owner's, while there is a guest
    uint32_t backMs_ = 0, triedMs_ = 0, leaveMs_ = 0;
    // Listening for the owner since, and for so long. First thing after a
    // start: a guest who starts it again and again could else keep them away.
    uint32_t callMs_ = 0 - kCallEveryMs, callForMs_ = 0;
    unsigned made_ = 0;
    Holder& user() { return holders_[guest_]; }
    const Holder& user() const { return holders_[guest_]; }
    void hold(bool guest, const Record& r, uint32_t nowMs);
    void heard(unsigned holder) { alone_[holder] = gone_[holder] = false; }
    void drop();
    void pairing(const lorapkt::Packet& p, const Now& now, uint32_t nowMs);
};

}  // namespace pairing
