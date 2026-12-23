// The timer's side of being paired: the pair it holds, the sealing of its
// packets (seal.h), the exchange that makes a new pair (pairing.h) and the
// channel it is on. lora.cpp gives it every packet and sends what it says.
//
//   unpaired    any base station's packets, unsealed, on channel 0. It can be
//               paired for kOpenMs after its power came on: the one who has
//               its cable is the owner, not somebody with a radio
//   paired      its own base station's only, sealed, on the pair's channel
//   damaged     the stored pair cannot be read: hears nobody until forgotten
//
// A pair ends in three ways: its base station says so, sealed; the timer's
// own page, once that base station has unlocked the timer (or the pair is
// damaged); or the USB plug in, out and in again within kUsbMs, for an owner
// whose base station is gone. The plug is inside the case.
//
// Updates run on channel 0: update mode, and a new image until it is kept.
//
// No ESP-IDF here: test/test_keeper.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "pair_record.h"
#include "pairing.h"
#include "seal.h"

namespace pairing {

constexpr uint32_t kOpenMs = 10 * 60 * 1000;
constexpr uint32_t kUsbMs = 20000;
constexpr uint32_t kTriedMs = 10000;     // how long an exchange given up is shown
// Without a good packet for so long the session ends: whatever it missed,
// recorded by somebody, is worth nothing then. Longer than an idle link's
// polls, a few of them lost.
constexpr uint32_t kSessionMs = 10000;

class Store {
public:
    virtual ~Store() = default;
    virtual bool save(const uint8_t* record, size_t n) = 0;   // and no owner's name: an old one is not theirs
    virtual bool saveOwner(const char* name) = 0;
    virtual bool erase() = 0;   // both
};

// A pair its own base station ends is gone from the storage at once, but
// still seals for so long: the reply that says so, and the same again if that
// one is lost. Longer than a command is sent for (base_link.h: kCmdExpireMs).
constexpr uint32_t kLeaveMs = 7000;

// Where the power comes from, as far as it matters here.
enum class Plug : uint8_t { Unknown, None, Usb, Other };

class Keeper {
public:
    enum class Is : uint8_t { Unpaired, Paired, Damaged };
    // What the lights should show.
    enum class Look : uint8_t { None, Open, Row, Tried };
    enum class Got : uint8_t {
        Nothing,
        Packet,   // for the link and the update: out, *m
        Send,     // out goes back at once, as it is
    };

    Keeper(uint32_t id, uint16_t linkNet, seal::Random random, Store& store)
        : id_(id), sealed_(linkNet), exchange_(id, random), random_(random), store_(store) {}

    // At the start. The stored record, n = 0: there is none; the owner's name
    // or "". cold: the power came on, and not only the program started again,
    // which anybody can ask an unpaired timer for.
    void begin(const uint8_t* record, size_t n, const char* owner, bool cold);

    // no: what speaks against a new pair now, apart from an old one and the
    // time. updating: in update mode.
    Got open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, No no, bool updating, uint32_t nowMs);
    // A reply or an ack for the air: its size, or 0.
    size_t close(const uint8_t* in, size_t n, uint8_t* out, size_t cap);
    // Often: a packet of the exchange that is due, its size or 0.
    size_t send(uint32_t nowMs, uint8_t* out, size_t cap);
    // An answer is still to go, on the channel its question came on.
    bool waits() const { return exchange_.waits(); }
    // The channel to be on unless waits(); updating: in update mode, or the
    // image is on trial.
    uint8_t channel(bool updating) const;

    // At every reading of the power.
    void plug(Plug p, uint32_t nowMs);
    // Its own base station lets the timer's page do more for a while.
    void unlock(uint32_t nowMs) { unlocked_ = is_ == Is::Paired, unlockMs_ = nowMs; }
    uint32_t unlockedLeftMs(uint32_t nowMs) const { return left(unlocked_, unlockMs_, kUnlockMs, nowMs); }
    // Whether somebody with a cable may forget the pair or install firmware.
    bool cableMay(uint32_t nowMs) const { return is_ != Is::Paired || unlockedLeftMs(nowMs); }
    // False if the storage does not take it. After it the timer can be paired
    // for kOpenMs.
    bool forget(uint32_t nowMs);
    // The same by its own base station, over the pair's own packets: false if
    // the storage does not take it, and then it stays paired. After it the
    // pair is only there to say so, for kLeaveMs.
    bool leave(uint32_t nowMs);
    bool setOwner(const char* name);

    Is is() const { return is_; }
    uint32_t id() const { return id_; }
    const char* owner() const { return owner_; }
    uint32_t openLeftMs(uint32_t nowMs) const { return is_ == Is::Unpaired ? left(open_, openMs_, kOpenMs, nowMs) : 0; }
    Look look(uint32_t nowMs) const;
    const Row& row() const { return exchange_.row(); }
    uint32_t rowLeftMs(uint32_t nowMs) const { return exchange_.rowLeftMs(nowMs); }

private:
    static uint32_t left(bool on, uint32_t fromMs, uint32_t forMs, uint32_t nowMs) {
        return on && nowMs - fromMs < forMs ? forMs - (nowMs - fromMs) : 0;
    }
    uint32_t id_;
    seal::Timer sealed_;
    Timer exchange_;
    seal::Random random_;
    Store& store_;
    Record kept_;
    char owner_[kOwnerBytes + 1] = "";
    Is is_ = Is::Unpaired;
    bool cold_ = false, open_ = false, unlocked_ = false, tried_ = false;
    bool leaving_ = false;
    uint32_t openMs_ = 0, unlockMs_ = 0, triedMs_ = 0, leaveMs_ = 0;
    uint32_t heardMs_ = 0;   // the last good packet of the session
    Plug plug_ = Plug::Unknown;
    bool usbOnce_ = false;   // it was in, first at usbMs_
    uint32_t usbMs_ = 0;
    void hold(const Record& r);
    void drop(uint32_t nowMs);
};

}  // namespace pairing
