// What pilots' own radios say of their channel (radio_ear.h), counted and
// noted with the time, to learn how well it is heard and how long the drone
// takes to follow. Nothing else is done with it: nobody is moved.
//
// A radio tells it three times within a second or so: that is one word here.
// Beside each stands when the timer in use first heard somebody on the new
// channel, and last on the one before.
//
// Whose word it was is in no answer, nor an address. Of strangers' radios
// there is one number for all, and never their channel.
// No Arduino here: test/test_radio_ear.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../../firmware/src/who_flies.h"
#include "radio_ear.h"

namespace radioEar {

class News {
public:
    static constexpr unsigned kPilots = 16, kWords = 8;
    static constexpr uint32_t kOneWordMs = 5000;     // since the packet before, on the same channel
    static constexpr uint32_t kFollowMs = 120000;    // so long the timer's list is read for a word
    static constexpr int kSameMhz = 10;              // as the page has it: a drone is measured beside its channel

    // The pilots' radios, 6 bytes each. Often: what is known of one that stays is kept.
    void pilots(const uint8_t (*uids)[6], unsigned n);
    // Each management frame, as read() takes it.
    void take(const uint8_t* frame, size_t n, int dbm, unsigned rate, uint32_t nowMs);
    // The timer in use: which start of it, its clock (this clock minus offset), and
    // whom it hears, as read at readMs; null if that is not known.
    struct Timer {
        uint32_t start;
        uint32_t offset;
        const who::View* heard;
        uint32_t readMs;
    };
    // Often. Null without a timer.
    void follow(const Timer* timer, uint32_t nowMs);
    // The members of a JSON object, without its brackets:
    // "packets": of pilots' radios, that tell a channel, each once however often it was sent again
    // "first": of them, heard the first time they were sent: all there is when goggles answer
    // "other": what else pilots' radios said, "strangers": packets of other radios that tell a channel,
    // "damaged": ESP-NOW that could not be read,
    // "words": the last kWords, the newest last, each {"mhz","was" (null: not known),"packets","ms" (this clock),
    //   "timer_ms" (null: no timer then),"came","left" (the timer's clock, null: not heard),"dbm","rate"}
    // Returns the length, 0 if it does not fit: kJsonCap always does.
    static constexpr size_t kJsonCap = 1500;
    size_t json(char* out, size_t cap) const;

private:
    struct Radio {
        uint8_t uid[6] = {};
        bool told = false;
        uint8_t channel = 0;
        uint32_t lastMs = 0;
        uint32_t word = 0;   // its last one's number
    };
    struct Word {
        uint32_t number = 0;   // 0: none
        uint8_t channel = 0, was = 0;
        bool hadOne = false;   // before
        uint16_t packets = 0;
        int8_t dbm = 0;
        uint8_t rate = 0;
        uint32_t ms = 0;
        bool timed = false, came = false, left = false, over = false;
        uint32_t start = 0, timerMs = 0, cameMs = 0, leftMs = 0;
    };
    // The last frames, to know one that is sent again.
    struct Last {
        bool used = false;
        uint8_t from[6] = {};
        uint16_t order = 0;
    };
    bool before(const Heard& h);

    Radio radios_[kPilots];
    unsigned radioCount_ = 0;
    Word words_[kWords];
    uint32_t number_ = 0;
    Last last_[8];
    unsigned at_ = 0;
    uint32_t packets_ = 0, first_ = 0, other_ = 0, strangers_ = 0, damaged_ = 0;
};

}  // namespace radioEar
