// The web server's connections that have not asked anything yet. The library's
// server takes one connection and waits for its request, up to 5 s for each
// line, before it looks at the next. Browsers open spare ones that stay silent,
// so the page waited for one of its own and called the base station lost.
//
// Here they wait side by side, and the one that asks first is served first.
// No Arduino here: test/test_silent_clients.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace base {

// What a connection has said so far, or its first kHead bytes: is it a request
// to its end? One that stops half way would hold up all the others. A longer
// one than that is taken for whole, and so is one of which more has come than
// can be seen: lwIP shows only the first piece of what waits.
constexpr size_t kHead = 512;
inline bool wholeRequest(const char* said, size_t n, size_t come) {
    if (n >= kHead || come > n) return true;
    for (size_t i = 0; i + 4 <= n; ++i)
        if (!memcmp(said + i, "\r\n\r\n", 4)) return true;
    return false;
}

// Client: an Arduino one, a handle that closes the connection with its last
// copy. Asks: whether its request has come, see wholeRequest().
template <typename Client, bool (*Asks)(Client&)>
class SilentClients {
public:
    // A browser has at most 6 to one address. With all places taken, the one
    // that has been silent for longest is closed for a new one.
    static constexpr unsigned kPlaces = 6;
    // A browser that uses a spare one just as it is closed sees an error, so
    // they are kept for longer than most of them are of use.
    static constexpr uint32_t kSilentMs = 30000;

    // Takes in all there are, from accept(), which gives an empty one when
    // there are no more. At most kPlaces, so that it always ends. One that has
    // asked keeps its place until it is served: with no other among them, the
    // new ones wait outside.
    template <typename Accept>
    void take(Accept accept, uint32_t nowMs) {
        for (unsigned i = 0; i < kPlaces; ++i) {
            unsigned silent = 0;
            while (count_ == kPlaces && silent < kPlaces && Asks(clients_[silent])) ++silent;
            if (silent == kPlaces) return;
            Client c = accept();
            if (!c) return;
            if (count_ == kPlaces) drop(silent);
            clients_[count_] = c;
            sinceMs_[count_++] = nowMs;
        }
    }

    // One that has asked, or an empty one. Those that are gone, or have not
    // asked for too long, are closed.
    Client next(uint32_t nowMs) {
        for (unsigned i = 0; i < count_;) {
            if (Asks(clients_[i])) {
                Client c = clients_[i];
                drop(i);
                return c;
            }
            if (nowMs - sinceMs_[i] >= kSilentMs || !clients_[i].connected()) drop(i);
            else ++i;
        }
        return Client();
    }

    unsigned count() const { return count_; }

private:
    void drop(unsigned at) {
        for (--count_; at < count_; ++at) clients_[at] = clients_[at + 1], sinceMs_[at] = sinceMs_[at + 1];
        clients_[count_] = Client();
    }
    Client clients_[kPlaces];   // the oldest first
    uint32_t sinceMs_[kPlaces] = {};
    unsigned count_ = 0;
};

}  // namespace base
