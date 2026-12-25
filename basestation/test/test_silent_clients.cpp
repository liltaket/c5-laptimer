// Connections that say nothing do not hold up the others (common/silent_clients.h).
#include <stdio.h>

#include <deque>
#include <memory>

#include "silent_clients.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// As NetworkClient: copies share the connection, the last one closes it.
struct Client {
    struct Line { int id, bytes = 0; bool there = true; };
    std::shared_ptr<Line> line;
    explicit operator bool() const { return (bool)line; }
    int available() const { return line ? line->bytes : 0; }
    bool connected() const { return line && line->there; }
};
using Clients = base::SilentClients<Client>;

struct Browser {
    std::deque<Client> waiting;   // connected, not taken in yet
    std::weak_ptr<Client::Line> open(int id, int bytes = 0) {
        waiting.push_back({std::make_shared<Client::Line>(Client::Line{id, bytes, true})});
        return waiting.back().line;
    }
    Client accept() {
        if (waiting.empty()) return {};
        Client c = waiting.front();
        waiting.pop_front();
        return c;
    }
};

int main() {
    constexpr unsigned kPlaces = Clients::kPlaces;
    {   // Behind silent ones a request is served at once, and they stay.
        Clients all;
        Browser b;
        std::weak_ptr<Client::Line> spare[4];
        for (int i = 0; i < 4; ++i) spare[i] = b.open(i);
        b.open(9, 80);
        all.take([&] { return b.accept(); }, 1000);
        Client c = all.next(1000);
        CHECK(c && c.line->id == 9);
        CHECK(!all.next(1000) && all.count() == 4);
        // A spare one that is used later is served then, whichever it is.
        spare[2].lock()->bytes = 10;
        c = all.next(4000);
        CHECK(c && c.line->id == 2 && all.count() == 3);
        CHECK(!spare[0].expired() && !spare[1].expired() && !spare[3].expired());
        // Its connection ends with the server's copy.
        c = Client();
        CHECK(spare[2].expired());
    }
    {   // Two with a request: the one that came first.
        Clients all;
        Browser b;
        b.open(1, 5);
        b.open(2, 5);
        all.take([&] { return b.accept(); }, 0);
        CHECK(all.next(0).line->id == 1);
        CHECK(all.next(0).line->id == 2);
        CHECK(!all.next(0) && !all.count());
    }
    {   // One that has gone is closed, but not before what it said is read.
        Clients all;
        Browser b;
        auto gone = b.open(1), said = b.open(2, 7);
        all.take([&] { return b.accept(); }, 0);
        gone.lock()->there = said.lock()->there = false;
        const Client c = all.next(10);
        CHECK(c && c.line->id == 2);
        CHECK(gone.expired() && !all.count());
    }
    {   // Silent for too long, also over the turn of the clock.
        Clients all;
        Browser b;
        const uint32_t from = 0xFFFFFF00u;
        auto spare = b.open(1);
        all.take([&] { return b.accept(); }, from);
        CHECK(!all.next(from + Clients::kSilentMs - 1) && !spare.expired());
        CHECK(!all.next(from + Clients::kSilentMs) && spare.expired());
    }
    {   // More than there is room for: the oldest silent ones make room.
        Clients all;
        Browser b;
        std::weak_ptr<Client::Line> spare[kPlaces];
        for (unsigned i = 0; i < kPlaces; ++i) spare[i] = b.open((int)i);
        b.open(90);
        b.open(91, 3);
        all.take([&] { return b.accept(); }, 0);
        CHECK(all.count() == kPlaces && b.waiting.size() == 2);
        all.take([&] { return b.accept(); }, 1);
        CHECK(all.count() == kPlaces && spare[0].expired() && spare[1].expired() && !spare[2].expired());
        CHECK(all.next(1).line->id == 91);
    }
    {   // More with a request than there is room for: every one is served, in its turn, and a silent one makes room.
        Clients all;
        Browser b;
        for (int i = 0; i < 3 * (int)kPlaces; ++i) b.open(i, 5);
        auto spare = b.open(90);
        for (int i = 0; i < 3 * (int)kPlaces; ++i) {
            all.take([&] { return b.accept(); }, (uint32_t)i);
            const Client c = all.next((uint32_t)i);
            CHECK(c && c.line->id == i);
        }
        CHECK(all.count() == 1 && !spare.expired());
        for (int i = 0; i < (int)kPlaces; ++i) b.open(i, 5);
        all.take([&] { return b.accept(); }, 50);
        CHECK(all.count() == kPlaces && spare.expired() && b.waiting.empty());
    }
    printf("test_silent_clients: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
