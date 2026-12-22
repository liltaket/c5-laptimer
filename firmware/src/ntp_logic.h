// The time of day from a time server (SNTP, RFC 4330): the packets, when to
// ask, and what is held in between. ntp.cpp does the asking.
//
// One question a few seconds after the timer got an address, then one every
// half hour. Without an answer the next ones come ever more seldom, up to an
// hour apart, and start anew with a new address. Never in a race, and not while
// the GPS gives the time.
// No ESP-IDF here: test/test_ntp.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ntp {

constexpr size_t kPacketBytes = 48;
constexpr int64_t kEveryUs = 1800LL * 1000000;
constexpr int64_t kSettleUs = 5LL * 1000000;    // from an address to the first question
constexpr int64_t kRetryUs = 60LL * 1000000;    // the first pause without an answer; doubled each time
constexpr int64_t kMaxPauseUs = 3600LL * 1000000;
constexpr uint32_t kMaxErrorMs = 1000;          // of an answer; a worse one is none

// The question. token: a random number the answer has to repeat. The timer's
// own clock is not told.
void ask(uint64_t token, uint8_t out[kPacketBytes]);

struct Answer {
    int64_t utcUs = 0;       // when the answer came
    uint32_t errorMs = 0;    // how far off it can be
};
// The answer to the question sent at sentUs, come at gotUs, both on the
// timer's clock. False if it is another's, or the server has no time to give.
bool read(const uint8_t* packet, size_t n, uint64_t token, int64_t sentUs, int64_t gotUs, Answer* out);

class Schedule {
public:
    // address: the timer's, with a way out to a network, 0 without one.
    // busy: now is a bad moment. True: ask now, and call done() after.
    bool step(int64_t nowUs, uint32_t address, bool busy);
    void done(int64_t nowUs, bool answered);

private:
    uint32_t address_ = 0;
    int64_t atUs_ = 0;       // the next question
    int64_t pauseUs_ = kRetryUs;
    bool asking_ = false;
};

// The time as last answered.
struct Held {
    bool known = false;
    int64_t atUs = 0, utcUs = 0;   // utcUs at atUs
    uint32_t errorMs = 0;
    // The time in ms at nowUs, and how far off it can be by now.
    bool utc(int64_t nowUs, int64_t* utcMs, uint32_t* error) const;
};

}  // namespace ntp
