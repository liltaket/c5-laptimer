// The timer's end of the radio: what a packet heard does, and what goes back.
// Passes, races and settings are the gate link's (gate_link.h), whose the
// timer is the keeper's (keeper.h) and its updates the Device's
// (ota_device.h); here is what the three have to do with each other. lora.cpp
// has the radio and the rest of the timer.
//
// No ESP-IDF here: the base station's tests run the whole link with it
// (basestation/test/test_pairs.cpp, test_ota_link.cpp).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "gate_link.h"
#include "keeper.h"
#include "ota_device.h"

class TimerEnd {
public:
    class Rest {   // of the timer
    public:
        virtual ~Rest() = default;
        // A command that is neither about a pair nor an update. False if it
        // cannot be carried out now (the base station sends it again); else
        // done, or refused for the reason in why.
        virtual bool execute(const gate::Poll& q, gate::Refusal& why) = 0;
        virtual gate::State state() = 0;   // for a reply
        virtual bool racing() = 0;         // or about to: nothing of a pair changes
        virtual uint8_t round() = 0;       // gate::kRaceStopped...
        virtual void stopRound() = 0;      // its owner has said so, whoever's it is
        // Somebody else than its owner uses it from now on: what they set is
        // not stored. False: all is as its owner had it. The answer is false if
        // that cannot be done now; asked again, and the same twice does nothing.
        virtual bool guest(bool) = 0;
        virtual bool raceFrom(uint32_t* ms) = 0;   // one is on, since then: a base station that starts now is given its passes only
        virtual bool dark() = 0;           // the lights have no power
        virtual uint8_t badCrc() { return 0; }
        // The laps on its flash (lap_store.h): whether any are saved in this
        // run, the newest one's place, those before a place (false: not now)
        // and forgetting up to one.
        virtual bool savesLaps() { return false; }
        virtual laps::Place newestSaved() { return 0; }
        virtual bool savedPage(laps::Place, gate::SavedPage*) { return false; }
        virtual void clearSaved(laps::Place) {}
        // The same of its power modes (mode_record.h).
        virtual bool savesModes() { return false; }
        virtual bool modesPage(laps::Place, gate::SavedPage*) { return false; }
        virtual void updateComes() {}      // it restarts for an update
        virtual void note(const char*) {}  // for the log
        virtual void guard(bool) {}        // passes come to the station from another task
    };
    TimerEnd(gate::Station& station, pairing::Keeper& keeper, ota::Device& device, Rest& rest)
        : station_(station), keeper_(keeper), device_(device), rest_(rest), serves_(serves()) {}

    struct Heard {
        size_t n = 0;        // what goes back, in out
        bool ours = false;   // it was for this timer
        bool poll = false;   // a base station polls it, or is about to: a hello
    };
    Heard hears(const uint8_t* air, size_t n, uint8_t (&out)[sx::kMaxPayload], uint32_t nowMs);
    // Often: the channel to be on (keeper.h). A guest's time ends here.
    uint8_t channel(uint32_t nowMs);

    // Whether the radio is at air::kNear and not at air::kModulation. Its base
    // station said from when on, and it lasts only as long as its polls come:
    // nothing has to be heard to end it, and a start knows nothing of it.
    bool near(uint32_t nowMs);
    static constexpr uint32_t kNearSoonMs = 15000;   // it begins within
    static constexpr uint16_t kNearHoldMs = 5000;    // the longest from one poll to the next

private:
    gate::Station& station_;
    pairing::Keeper& keeper_;
    ota::Device& device_;
    Rest& rest_;
    uint16_t seq_ = 0;
    // Whom the timer follows: 0 its owner or anybody, else a guest. Laps from
    // before a guest are not theirs. After a start there are none.
    unsigned serves() const { return keeper_.guest() ? keeper_.made() + 1 : 0; }
    unsigned serves_;
    bool guestSince_ = false;   // since the start, at guestMs_
    uint32_t guestMs_ = 0;
    uint16_t ownFrom_ = 1;      // the first pass since then: on its owner's channels, if there is no guest
    uint16_t flewS(uint32_t nowMs);
    void follow(uint32_t nowMs);
    // The rest of the timer has to know of a guest, and of each new one: they
    // begin with the owner's settings. Until it does, no command is carried out.
    bool settle();
    bool settled_ = true, told_ = false, afresh_ = false;
    gate::Slot own_[gate::kSeats];   // the owner's seats, while there is a guest
    bool ownIsOn(unsigned seat, const gate::Slot (&now)[gate::kSeats]) const;
    // Not inline: the state would lie on the LoRa task's stack below every poll.
    __attribute__((noinline)) uint8_t ownOff();
    gate::SavedPage page_;   // for the poll in hand, if havePage_
    bool havePage_ = false;
    bool near_ = false;        // from nearFromMs_, and until nearHoldMs_ after the last poll
    uint32_t nearFromMs_ = 0;  // then the last poll since
    uint16_t nearHoldMs_ = 0;
    bool mayBeNear() const { return keeper_.paired() && !keeper_.guest() && !device_.updateMode(); }
    bool goNear(const gate::Poll& q, uint32_t nowMs);
    bool saved(const gate::Poll& q, gate::Refusal& why);
    pairing::Keeper::Now now(uint32_t nowMs);
    bool execute(const gate::Poll& q, gate::Refusal& why, uint32_t nowMs);
    bool update(const lorapkt::Packet& d, Heard& h, uint8_t (&out)[sx::kMaxPayload], uint32_t nowMs);
    size_t poll(const gate::Poll& q, uint8_t (&reply)[sx::kMaxPayload], uint32_t nowMs);
};
