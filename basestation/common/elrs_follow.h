// Follows an ExpressLRS transmitter by listening alone (elrs_air.h has the
// packets): waits on the sync channel for a sync packet, then keeps a clock
// of its own, slot by slot, that says which channel to listen on. The end of
// each packet that passes corrects that clock: its phase, and how far the
// transmitter's crystal is from ours, so it stays right through lost packets
// and silent slots.
//
// The caller has the radio. It listens on channel(), hands over each packet
// with the time it ended, calls tick() all the time, and after either looks
// at channel() again. Times are uint32_t microseconds that wrap.
//
// It is lost, and we wait on the sync channel again, once too many hops had no
// packet: each one adds to a doubt and each one with a packet takes kPays off
// it, up to kLostUs of hops. So any gap shorter than that is bridged. Time
// since the last packet would not do: when the handset gives no new data for a
// moment the transmitter's slot counter goes on and its hop position stands
// still, and from then on the two hop orders still meet on a channel now and
// then, on a few of the 240 places, and packets pass there for ever. Only a
// sync packet tells the new hop position.
//
// The old clock goes on for kKeepUs: a handset that was out of reach, and
// sends no sync packets while armed, is found again by a stick packet on the
// hop order's next visit to the sync channel. If it stood still and is only in
// another block of the hop order, kProveHops without a packet show that, and
// the old clock is given up.
//
// A change of the rate or the switch mode is announced by sync packets, and
// then the transmitter's counters start again. So for kChangeUs after such a
// sync packet kQuietSlots with nothing in them are enough to go to the sync
// channel, where it starts. The switch mode it announced holds from there.
//
// In a silent slot only a sync packet counts. The pilot's own receiver answers
// there with a check that is right, and what it says is no stick packet, nor
// does its time tell it from one. A data packet can be followed by a sync
// packet that makes every other slot silent for a while: from the data packet
// on those are taken for silent until a sync packet says what holds. If that
// goes unheard, or the one that ends it, half of the sticks are dropped until
// the next one. Only if the data packet and its sync packet are both missed,
// and the pilot's receiver has power, its answers can pass for sticks until
// the next sync packet: nothing can tell them (at LoRa 500 Hz earlyUs() should).
//
// No Arduino here and no heap: test/test_elrs.cpp.
#pragma once

#include <stdint.h>

#include "elrs_air.h"

namespace elrs {

enum class State : uint8_t {
    Nothing,      // no packet that says anything: no handset, or only noise
    Unmatched,    // packets in this rate's rhythm, none a sync packet that passes: another binding
                  // phrase or ExpressLRS version, or a handset that sends no sync packets just now
    Following,
    Lost,         // followed one before, nothing from it now
    OtherRate,    // its last sync packets named another rate: otherRate()
};

// Slots that were to have a packet, and what came. A run of missing packets
// counts once a packet is heard after it, so a handset switched off is no
// loss: that is timesLost. One that stops after it announced a change is in
// neither.
// Expected and received leave out silent slots and the whole sync channel, one
// hop in 80: how many of its packets are sync packets varies, and a missing
// one does not say what it was. On the other channels a sync packet heard is
// in neither number, and one missed, a few for each change, is a lost packet.
struct Counts {
    uint32_t expected = 0, received = 0;   // sticks and data; the difference is lost
    uint32_t gaps = 0;                     // over kGapSlots slots from one packet that passed to the next
    uint32_t longestGap = 0;               // slots
    uint32_t timesLost = 0;
    uint32_t syncs = 0;
    uint32_t failed = 0;                   // heard, and not the transmitter's (noise, others', damaged) or in a
                                           // slot that is or may be silent
};
constexpr unsigned kGapSlots = 2;

class Follower {
public:
    static constexpr uint32_t kLostUs = 1000000;
    // Four hops without a packet for one with: a link so bad cannot be flown,
    // and places that only seem to fit are one in 30.
    static constexpr unsigned kPays = 4;
    static constexpr unsigned kProveHops = 3;
    static constexpr uint32_t kKeepUs = 30000000;
    // The clock's corrections by each packet: a quarter of the error to the
    // phase, 1/1024 of it to the slot's length. That settles in half a
    // second, and jitter of the packet ends hardly moves the length, which
    // a long gap is bridged with.
    static constexpr int kPhaseShift = 2, kLengthShift = 10;
    static constexpr uint32_t kMaxPpm = 200;   // between two crystals
    static constexpr uint32_t kChangeUs = 1000000;
    static constexpr unsigned kQuietSlots = 3;
    // Packets of a transmitter that is not ours come a whole number of slots
    // apart, noise does not: so many pairs within kRhythmUs in kRhythmForUs.
    static constexpr uint32_t kRhythmForUs = 3000000;
    static constexpr int32_t kRhythmUs = 12;
    static constexpr unsigned kRhythmPairs = 6;

    // From nothing, counts included.
    void start(const Rate& rate, const uint8_t uid[kUidBytes], uint32_t nowUs);
    void resetCounts() {
        counts_ = Counts();
        fresh_ = true;
    }

    enum class Heard : uint8_t { No, Sync, Data, Sticks };
    // A packet and when it ended. Sticks: counter() is its slot counter.
    Heard packet(const uint8_t bytes[kPacket], uint32_t endUs);
    // Moves on from slots whose packet did not come. After packet() for
    // whatever has been heard, as it takes that for missing otherwise.
    void tick(uint32_t nowUs);

    uint8_t channel() const { return state_ == State::Following ? hops_[hop_] : kSyncChannel; }
    State state() const;
    uint8_t otherRate() const { return otherRate_; }   // the number its sync packets named, 0 none
    uint8_t counter() const { return heardCounter_; }
    uint8_t switches() const { return switches_; }
    uint8_t silentEvery() const { return silentEvery_; }
    // The transmitter's crystal against ours: over 0, its slots are longer.
    int ppm() const;
    const Counts& counts() const { return counts_; }
    // How far from its slot's end a packet may end: a third of the time to
    // the next slot. The rest is for the move to the next channel.
    int32_t windowUs() const { return (rate_->slotUs - rate_->airUs) / 3; }
    // And how much too early: less while it follows and its clock is good, as
    // the answers of the pilot's receiver end early at LoRa 500 Hz.
    int32_t earlyUs() const { return state_ == State::Following ? windowUs() / 2 : windowUs(); }

private:
    bool clockRuns() const { return state_ == State::Following || keeping_; }
    void adopt(const Sync& s, uint32_t endUs);
    void next();             // slot
    void missed();
    bool onSyncChannel() const { return hop_ % kHopBlock == 0; }
    // The slot awaited is silent, or may be.
    bool silent() const { return (silentEvery_ && counter_ % silentEvery_ == 0) || (dataHeard_ && counter_ % 2 == 0); }
    unsigned lostHops() const { return kLostUs / rate_->slotUs / rate_->slotsPerHop; }
    void heard(int32_t errorUs, uint32_t endUs, bool sync);
    void addQ16(int32_t q16);
    void rhythm(uint32_t endUs);

    const Rate* rate_ = &kLora500;
    uint8_t uid_[kUidBytes] = {};
    Keys keys_;
    uint8_t hops_[kHops] = {};

    State state_ = State::Nothing;   // Nothing, Following or Lost; state() tells the others
    bool keeping_ = false;           // the clock goes on, listening on the sync channel
    bool proven_ = true;             // a packet came on another channel since the kept clock found it
    unsigned doubt_ = 0;             // hops, up to lostHops()
    bool hopHeard_ = false;          // a packet passed in this hop, not on the sync channel
    uint8_t otherRate_ = 0, switches_ = 0, silentEvery_ = 0;
    bool announced_ = false;         // a change, at most kChangeUs ago
    uint32_t announcedUs_ = 0;
    bool dataHeard_ = false;         // and no sync packet since

    // The slot whose packet is awaited, and when that packet ends.
    uint8_t counter_ = 0, hop_ = 0;
    uint32_t endUs_ = 0;
    uint16_t endFrac_ = 0;           // of a microsecond / 65536
    uint32_t slotQ16_ = 0;           // the slot's length, microseconds x 65536
    uint32_t sinceHeard_ = 0;        // slots ended since the last packet that passed
    uint32_t quiet_ = 0;             // of those, not silent
    uint32_t missing_ = 0;           // of those, not on the sync channel
    bool fresh_ = true;              // no gap is known before the first packet
    uint8_t heardCounter_ = 0;
    Counts counts_;

    bool anyFailed_ = false, unmatched_ = false;
    uint32_t failedEndUs_ = 0, rhythmFromUs_ = 0;
    unsigned pairs_ = 0;
};

}  // namespace elrs
