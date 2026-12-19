// Direct-cable DHCP server mode (src/direct_dhcp.cpp): when the timer serves
// addresses, and that it stops as soon as another DHCP server is heard.
#include "direct_dhcp.h"

#include <stdio.h>
#include <string.h>

#include <vector>

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using directdhcp::Action;
using directdhcp::Mode;

static constexpr int64_t kS = 1000000, kPass = 500000;   // the watch task runs every 0.5 s

// Runs the mode from `from` to `to` (seconds) and returns what it did, in order.
static std::vector<Action> run(Mode& m, double from, double to, bool linkUp, bool lease) {
    std::vector<Action> out;
    for (int64_t t = (int64_t)(from * kS); t < (int64_t)(to * kS); t += kPass) {
        Action a = m.step(t, linkUp, lease);
        if (a != Action::None) out.push_back(a);
    }
    return out;
}

static int count(const std::vector<Action>& v, Action a) {
    int n = 0;
    for (Action x : v) n += x == a;
    return n;
}

static void directCable() {
    Mode m;
    // Link at 1 s, no answer: serves from 16 s on, and probes while it does.
    auto a = run(m, 1, 16, true, false);
    CHECK(a.empty());
    a = run(m, 16, 17, true, false);
    CHECK(count(a, Action::EnterDirect) == 1);
    CHECK(m.direct());
    // The switch restarts the link: a short drop changes nothing.
    a = run(m, 17, 19, false, false);
    CHECK(a.empty());
    a = run(m, 19, 40, true, false);
    CHECK(count(a, Action::Probe) >= 5);
    CHECK(count(a, Action::LeaveDirect) == 0);
    CHECK(m.direct());
    // Cable out: back to DHCP once it has been out a few seconds.
    a = run(m, 40, 45, false, false);
    CHECK(count(a, Action::LeaveDirect) == 1);
    CHECK(!m.direct());
}

static void slowServer() {
    Mode m;
    run(m, 0, 20, true, false);
    CHECK(m.direct());
    // The probe hears the real network's server: leave at once ...
    m.otherServer();
    auto a = run(m, 20, 20.5, true, false);
    CHECK(count(a, Action::LeaveDirect) == 1);
    CHECK(!m.direct());
    // ... and never serve on this link again, lease or not.
    a = run(m, 20.5, 200, true, false);
    CHECK(count(a, Action::EnterDirect) == 0);
    // A drop from the switch itself (shorter than the cable-out time) keeps that.
    a = run(m, 200, 202, false, false);
    a = run(m, 202, 300, true, false);
    CHECK(count(a, Action::EnterDirect) == 0);
    // Unplugged and plugged into a computer: serves again.
    run(m, 300, 305, false, false);
    a = run(m, 305, 330, true, false);
    CHECK(count(a, Action::EnterDirect) == 1);
}

static void leaseMeansNetwork() {
    Mode m;
    run(m, 0, 5, true, true);   // a lease: a DHCP server is there
    auto a = run(m, 5, 100, true, false);   // lease lost (server gone): still never serve
    CHECK(count(a, Action::EnterDirect) == 0);
    CHECK(m.otherServerSeen());
}

static std::vector<uint8_t> reply(int type, const uint8_t server[4], bool withServerId = true) {
    std::vector<uint8_t> p(300, 0);
    p[0] = 2;
    p[236] = 99, p[237] = 130, p[238] = 83, p[239] = 99;
    size_t i = 240;
    p[i++] = 1, p[i++] = 4, p[i++] = 255, p[i++] = 255, p[i++] = 255, p[i++] = 0;   // subnet mask first
    p[i++] = 53, p[i++] = 1, p[i++] = (uint8_t)type;
    if (withServerId) {
        p[i++] = 54, p[i++] = 4;
        for (int k = 0; k < 4; ++k) p[i++] = server[k];
    } else {
        memcpy(&p[20], server, 4);   // siaddr only
    }
    p[i++] = 255;
    return p;
}

static void packets() {
    const uint8_t mac[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    uint8_t d[directdhcp::kDiscoverSize];
    CHECK(directdhcp::buildDiscover(d, sizeof d - 1, mac, 1) == 0);
    CHECK(directdhcp::buildDiscover(d, sizeof d, mac, 0x01020304) == 300);
    CHECK(d[0] == 1 && d[1] == 1 && d[2] == 6);
    CHECK(d[4] == 1 && d[5] == 2 && d[6] == 3 && d[7] == 4);
    CHECK(d[10] == 0x80);   // broadcast flag
    CHECK(!memcmp(d + 28, mac, 6));
    CHECK(d[236] == 99 && d[237] == 130 && d[238] == 83 && d[239] == 99);
    CHECK(d[240] == 53 && d[241] == 1 && d[242] == 1 && d[243] == 255);
    // Our own DISCOVER is a request, not a reply.
    const uint8_t ours[4] = {192, 168, 4, 1}, router[4] = {192, 168, 1, 1};
    CHECK(!directdhcp::fromOtherServer(d, sizeof d, ours));

    auto offer = reply(2, router);
    CHECK(directdhcp::fromOtherServer(offer.data(), offer.size(), ours));
    auto ack = reply(5, router), nak = reply(6, router), inform = reply(8, router);
    CHECK(directdhcp::fromOtherServer(ack.data(), ack.size(), ours));
    CHECK(directdhcp::fromOtherServer(nak.data(), nak.size(), ours));
    CHECK(!directdhcp::fromOtherServer(inform.data(), inform.size(), ours));
    auto self = reply(2, ours);
    CHECK(!directdhcp::fromOtherServer(self.data(), self.size(), ours));   // our own server's offer
    auto bySiaddr = reply(2, router, false);
    CHECK(directdhcp::fromOtherServer(bySiaddr.data(), bySiaddr.size(), ours));
    const uint8_t none[4] = {0, 0, 0, 0};
    auto anonymous = reply(2, none, false);
    CHECK(!directdhcp::fromOtherServer(anonymous.data(), anonymous.size(), ours));
    // Truncated or damaged packets are not trusted.
    CHECK(!directdhcp::fromOtherServer(offer.data(), 239, ours));
    auto badCookie = offer;
    badCookie[236] = 0;
    CHECK(!directdhcp::fromOtherServer(badCookie.data(), badCookie.size(), ours));
    auto cut = offer;
    cut[247] = 200;   // option 53's length runs past the end
    CHECK(!directdhcp::fromOtherServer(cut.data(), 250, ours));
}

int main() {
    directCable();
    slowServer();
    leaseMeansNetwork();
    packets();
    printf("direct DHCP: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
