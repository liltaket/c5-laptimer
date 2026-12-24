// Questions for the state that wait for news. A page that has read all there
// is asks again at once, and gets its answer when a pass comes in or the race
// moves on, or after kMostMs with what is as it was. So it knows of a pass as
// soon as the base station does, and asks no oftener than when it rested
// between two questions.
//
// They are few: a page that finds no place is answered at once and rests as
// before. Four, as a browser has six connections to one address for all its
// tabs, and a command must not wait for one; and as they fit in lwIP's beside
// the silent ones (silent_clients.h), see main.cpp.
// No Arduino here: test/test_held_answers.cpp.
#pragma once

#include <stdint.h>

namespace base {

// Client: an Arduino one, a handle that closes the connection with its last copy.
template <typename Client>
class HeldAnswers {
public:
    static constexpr unsigned kPlaces = 4;
    static constexpr uint32_t kMostMs = 250;   // the page's rest without this

    struct Held {
        Client client;
        uint32_t since = 0, news = 0, untilMs = 0;
    };

    // news: what its page knows. False without a place.
    bool hold(const Client& client, uint32_t since, uint32_t news, uint32_t ms, uint32_t nowMs) {
        if (count_ == kPlaces) return false;
        held_[count_++] = {client, since, news, nowMs + (ms < kMostMs ? ms : kMostMs)};
        return true;
    }

    // One whose answer is due, those that have waited longest first. False
    // when there is none. Those whose page has gone are dropped.
    bool next(uint32_t news, uint32_t nowMs, Held* out) {
        for (unsigned i = 0; i < count_;) {
            const bool there = held_[i].client.connected();
            if (there && held_[i].news == news && (int32_t)(nowMs - held_[i].untilMs) < 0) {
                ++i;
                continue;
            }
            if (there) *out = held_[i];
            for (--count_; i < count_; ++i) held_[i] = held_[i + 1];
            held_[count_] = Held();
            if (there) return true;
            i = 0;
        }
        return false;
    }

    unsigned count() const { return count_; }

private:
    Held held_[kPlaces];   // the oldest first
    unsigned count_ = 0;
};

}  // namespace base
