// Connections that say nothing do not hold up the others (common/silent_clients.h).
#include <stdio.h>

#include <algorithm>
#include <deque>
#include <memory>
#include <string>

#include "silent_clients.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// As NetworkClient: copies share the connection, the last one closes it.
struct Client {
    struct Line { int id, bytes = 0; bool there = true; int piece = 1 << 20; };
    std::shared_ptr<Line> line;
    explicit operator bool() const { return (bool)line; }
    int available() const { return line ? line->bytes : 0; }
    bool connected() const { return line && line->there; }
};
// Its first bytes, of which `bytes` have come, the first `piece` of them in a piece of their own.
const std::string kRequest = "GET /api/state HTTP/1.1\r\nHost: x\r\n\r\n";
bool asks(Client& c) {
    if (!c.line) return false;
    const size_t seen = std::min({(size_t)c.line->bytes, (size_t)c.line->piece, kRequest.size()});   // only the first piece
    return base::wholeRequest(kRequest.data(), seen, c.line->bytes > (int)kRequest.size() ? seen : (size_t)c.line->bytes);
}
constexpr int kAll = 80;   // the whole request
using Clients = base::SilentClients<Client, asks>;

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
        b.open(9, kAll);
        all.take([&] { return b.accept(); }, 1000);
        Client c = all.next(1000);
        CHECK(c && c.line->id == 9);
        CHECK(!all.next(1000) && all.count() == 4);
        // A spare one that is used later is served then, whichever it is.
        spare[2].lock()->bytes = kAll;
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
        b.open(1, kAll);
        b.open(2, kAll);
        all.take([&] { return b.accept(); }, 0);
        CHECK(all.next(0).line->id == 1);
        CHECK(all.next(0).line->id == 2);
        CHECK(!all.next(0) && !all.count());
    }
    {   // One that has gone is closed, but not before what it said is read.
        Clients all;
        Browser b;
        auto gone = b.open(1), said = b.open(2, kAll);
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
        b.open(91, kAll);
        all.take([&] { return b.accept(); }, 0);
        CHECK(all.count() == kPlaces && b.waiting.size() == 2);
        all.take([&] { return b.accept(); }, 1);
        CHECK(all.count() == kPlaces && spare[0].expired() && spare[1].expired() && !spare[2].expired());
        CHECK(all.next(1).line->id == 91);
    }
    {   // More with a request than there is room for: every one is served, in its turn, and a silent one makes room.
        Clients all;
        Browser b;
        for (int i = 0; i < 3 * (int)kPlaces; ++i) b.open(i, kAll);
        auto spare = b.open(90);
        for (int i = 0; i < 3 * (int)kPlaces; ++i) {
            all.take([&] { return b.accept(); }, (uint32_t)i);
            const Client c = all.next((uint32_t)i);
            CHECK(c && c.line->id == i);
        }
        CHECK(all.count() == 1 && !spare.expired());
        for (int i = 0; i < (int)kPlaces; ++i) b.open(i, kAll);
        all.take([&] { return b.accept(); }, 50);
        CHECK(all.count() == kPlaces && spare.expired() && b.waiting.empty());
    }
    {   // Half a request waits like a silent one: it does not hold up the whole ones, and makes room for them.
        Clients all;
        Browser b;
        std::weak_ptr<Client::Line> half[kPlaces];
        for (unsigned i = 0; i < kPlaces; ++i) half[i] = b.open((int)i, 12);
        all.take([&] { return b.accept(); }, 0);
        CHECK(!all.next(0) && all.count() == kPlaces);
        b.open(90, kAll);
        all.take([&] { return b.accept(); }, 1);
        CHECK(half[0].expired() && !half[1].expired());
        CHECK(all.next(1).line->id == 90);
        half[3].lock()->bytes = kAll;   // the rest has come
        CHECK(all.next(2).line->id == 3 && all.count() == kPlaces - 2);
        CHECK(!all.next(Clients::kSilentMs) && !all.count());
    }
    {   // A head that comes in two pieces, of which only the first can be looked at, is served when the second is there.
        Clients all;
        Browser b;
        auto two = b.open(1, 12);
        two.lock()->piece = 12;
        all.take([&] { return b.accept(); }, 0);
        CHECK(!all.next(0) && all.count() == 1);
        two.lock()->bytes = (int)kRequest.size();
        const Client c = all.next(5);
        CHECK(c && c.line->id == 1 && !all.count());
    }
    {   // Where a request ends, and one with a longer head than is looked at.
        const std::string s = kRequest;
        CHECK(!base::wholeRequest(s.data(), 0, 0) && !base::wholeRequest(s.data(), 3, 3) && !base::wholeRequest(s.data(), s.size() - 1, s.size() - 1));
        CHECK(base::wholeRequest(s.data(), s.size(), s.size()));
        const std::string upload = s + "body";
        CHECK(base::wholeRequest(upload.data(), upload.size(), upload.size()));
        const std::string longer(base::kHead, 'x');
        CHECK(!base::wholeRequest(longer.data(), base::kHead - 1, base::kHead - 1) && base::wholeRequest(longer.data(), base::kHead, base::kHead));
    }
    printf("test_silent_clients: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
