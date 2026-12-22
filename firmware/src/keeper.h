// The timer's side of being paired: the pair it holds, the sealing of its
// packets (seal.h), the exchange that makes a new pair (pairing.h) and the
// channel it is on. lora.cpp gives it every packet and sends what it says.
//
//   unpaired    any base station's packets, unsealed, on channel 0; can be paired
//   paired      its own base station's only, sealed, on the pair's channel
//   opened      paired, but another can take it over for kOpenMs: on channel 0,
//               the old pair holds until the new one is stored
//   damaged     the stored pair cannot be read: hears nobody until opened
//               or forgotten from the timer's own page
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

constexpr uint32_t kOpenMs = 120000;
constexpr uint32_t kTriedMs = 10000;   // how long an exchange given up is shown

class Store {
public:
    virtual ~Store() = default;
    virtual bool save(const uint8_t* record, size_t n) = 0;
    virtual bool erase() = 0;
};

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

    // The stored record at the start; n = 0: there is none.
    void begin(const uint8_t* record, size_t n);

    // no: what speaks against a new pair now, apart from an old one.
    Got open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, No no, uint32_t nowMs);
    // A reply or an ack for the air: its size, or 0.
    size_t close(const uint8_t* in, size_t n, uint8_t* out, size_t cap);
    // Often: a packet of the exchange that is due, its size or 0.
    size_t send(uint32_t nowMs, uint8_t* out, size_t cap);
    // An answer is still to go, on the channel its question came on.
    bool waits() const { return exchange_.waits(); }
    // The channel to be on unless waits(); updating: in update mode, or the
    // image is on trial.
    uint8_t channel(bool updating, uint32_t nowMs) const;

    // From the timer's own page. False if the storage does not take it.
    void allow(bool on, uint32_t nowMs) { open_ = on, openMs_ = nowMs; }
    bool forget();

    Is is() const { return is_; }
    uint32_t id() const { return id_; }
    uint8_t pairChannel() const { return kept_.channel; }
    uint32_t openLeftMs(uint32_t nowMs) const { return open_ && nowMs - openMs_ < kOpenMs ? kOpenMs - (nowMs - openMs_) : 0; }
    Look look(uint32_t nowMs) const;
    const Row& row() const { return exchange_.row(); }

private:
    uint32_t id_;
    seal::Timer sealed_;
    Timer exchange_;
    seal::Random random_;
    Store& store_;
    Record kept_;
    Is is_ = Is::Unpaired;
    bool open_ = false, tried_ = false;
    uint32_t openMs_ = 0, triedMs_ = 0;
    void hold(const Record& r);
};

}  // namespace pairing
