// The base station's side of being paired: the pair it holds, making a new
// one with a timer (firmware/src/pairing.h), and the channel its radio is on.
//
// The channels are the timer's (firmware/src/pair_record.h). Everybody's is
// where unpaired timers are, and where updates run. A pair has one of the
// others. A timer that does not answer may be on either, as in an update or
// opened to another base station, so the link then looks on both.
//
// Add, in this order: the pair is stored as pending, the timer stores it and
// says so, then it is this one's pair. A base station that starts again in
// between goes on asking, so neither end is left with a pair the other does
// not have.
//
// /api/pair:
//   GET   {"ok":true,"state":"unpaired|paired|damaged","id":"1A2B3C4D" or null,"khz":2482600,
//          "step":"idle|finding|exchanging|row|adding|added|forgetting|failed","why":null or a text,
//          "found":[{"id":"1A2B3C4D","rssi":-60,"no":null or a text}],
//          "row":["red","blue","white","blue"] or null,"left_s":20}
//   POST  do=find                  look for timers that can be paired
//         do=blink&id=1A2B3C4D     that one shows a row of colours, and so does the page
//         do=add                   the rows are the same
//         do=cancel                nothing of it; a pair not confirmed yet is dropped here
//         do=forget                both ends forget the pair; &alone=1: this end only
//
// Nothing of a key is ever in an answer. No Arduino or ESP-IDF here:
// test/test_pairs.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../../firmware/src/pair_record.h"
#include "../../firmware/src/pairing.h"
#include "base_link.h"

namespace base {

class Pairs {
public:
    enum class Slot : uint8_t { Pair, Pending };
    class Keep {
    public:
        virtual ~Keep() = default;
        virtual bool save(Slot slot, const uint8_t* record, size_t n) = 0;   // n = 0: gone
    };
    Pairs(Link& link, seal::Random random, Keep& keep) : link_(link), random_(random), keep_(keep), exchange_(random) {}

    // What is stored, at the start; n = 0: nothing.
    void begin(const uint8_t* pair, size_t n, const uint8_t* pending, size_t m, uint32_t nowMs);

    // Pairing has the radio: the link sends nothing.
    bool active() const;
    // The link may not talk at all: the stored pair cannot be read.
    bool closed() const { return damaged_; }
    size_t poll(uint32_t nowMs, uint8_t* out, size_t cap);
    void sendDone(uint32_t nowMs) { exchange_.sendDone(nowMs); }
    // True if it was one for this.
    bool received(const uint8_t* data, size_t n, int rssi, uint32_t nowMs);
    // Often; and where the radio should be then, between packets. fast: the
    // update's fast mode is on. away: an update has the timer on everybody's
    // channel; it is looked for there first.
    // moving: it may have left without a word (ota_update.h).
    uint32_t khz(bool fast, bool away, bool moving, uint32_t nowMs);

    // hold: why there is no pairing now (a race, an update), or null.
    int api(const char* method, const char* form, const char* hold, uint32_t nowMs, char* out, size_t cap, size_t* len);

private:
    using State = pairing::Base::State;
    static constexpr uint32_t kListenMs = 3000;   // on each channel: longer than an idle set's poll gap
    // For a timer that does not answer: so many polls where it should be (it
    // answered there last, or an update takes it there), then one on the
    // other channel, which it answers if it is there. Sooner while an update
    // moves it.
    static constexpr unsigned kLookPolls = 4, kMovingPolls = 3;
    Link& link_;
    seal::Random random_;
    Keep& keep_;
    pairing::Base exchange_;
    pairing::Record have_, pending_;
    bool paired_ = false, damaged_ = false, adding_ = false, forgetting_ = false;
    const char* why_ = nullptr;   // of a step that failed here
    // choosing a channel, while the row is on the page
    uint32_t listenMs_ = 0;
    uint8_t listenOn_ = 0;        // 1 to kChannels - 1; 0: not yet; kChannels: done
    unsigned heard_[pairing::kChannels] = {};
    bool wanted_ = false;         // Add was pressed before it was done
    // looking for the timer
    bool common_ = false;         // on everybody's channel
    bool expected_ = false;       // it should be there
    bool away_ = false;
    unsigned lookedFrom_ = 0;     // Link::silent() at the last change
    uint32_t khz_ = pairing::khz(0);
    void follow(uint32_t nowMs);
    void add(uint32_t nowMs);
    void hold(const pairing::Record& r);
    bool forget();
    const char* act(const char* form, const char* hold, uint32_t nowMs);
};

}  // namespace base
