// Direct-cable DHCP server mode (src/direct_dhcp.cpp): when the timer serves
// addresses, and that it stops as soon as another DHCP server is heard.
#include "direct_dhcp.h"

#include <stdio.h>
#include <string.h>

#include <vector>

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using directdhcp::Action;
using directdhcp::Listener;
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

// ---- one computer on the cable, or a network ----

static const uint8_t kOurs[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
static const uint8_t kRouterIp[4] = {192, 168, 1, 1};

// An Ethernet frame from device `from` with this DHCP message; type 0: an ARP question.
static std::vector<uint8_t> frame(uint8_t from, uint8_t type, const uint8_t* server = nullptr) {
    std::vector<uint8_t> f(14, 0xFF);
    const uint8_t mac[6] = {0x0A, 0, 0, 0, 0, from};
    memcpy(&f[6], mac, 6);
    f[12] = 0x08, f[13] = type ? 0x00 : 0x06;
    if (!type) return f.resize(60, 0), f;
    const bool answer = type == 2 || type == 5 || type == 6;
    std::vector<uint8_t> ip(28, 0), dhcp = reply(type, server ? server : kRouterIp, server != nullptr);
    if (!answer) dhcp[0] = 1;
    ip[0] = 0x45, ip[9] = 17;
    ip[21] = answer ? 67 : 68, ip[23] = answer ? 68 : 67;
    f.insert(f.end(), ip.begin(), ip.end());
    f.insert(f.end(), dhcp.begin(), dhcp.end());
    return f;
}

// The timer on a cable, as eth.cpp runs it: its own server restarts the link.
struct Cable {
    struct Frame {
        double at;
        std::vector<uint8_t> bytes;
    };
    std::vector<Frame> frames;
    double out = 1e9, in = 1e9;    // the cable is unplugged and plugged in again
    double leaseFrom = 1e9;        // a server answers the timer from then on
    Mode mode;
    Listener heard;
    double entered = -1, left = -1;
    int entries = 0;

    void send(double at, std::vector<uint8_t> bytes) { frames.push_back({at, bytes}); }
    // A computer asks as they do: again and again, with longer pauses.
    void asks(uint8_t who, double from, double to = 1e9) {
        for (double at = from, pause = 1.3; at < to && at < from + 200; at += pause, pause = pause < 8 ? pause * 2 : 8)
            send(at, frame(who, 1));
    }
    void run(double to) {
        double upFrom = 0;
        for (int64_t t = 0; t < (int64_t)(to * kS); t += kPass) {
            const double s = (double)t / kS;
            const bool up = !(s >= out && s < in) && s >= upFrom;
            if (up)
                for (const Frame& f : frames)
                    if (f.at >= s && f.at < s + 0.5) heard.frame(f.bytes.data(), f.bytes.size(), kOurs, (int64_t)(f.at * kS));
            // A server's answer to the timer's own question reaches the listener too.
            if (up && s >= leaseFrom && mode.direct()) mode.otherServer();
            const Action a = mode.step(t, up, s >= leaseFrom && !mode.direct(), heard);
            if (mode.forgetHeard()) heard = Listener();
            if (a == Action::EnterDirect) ++entries, entered = s, upFrom = s + 2;
            if (a == Action::LeaveDirect) left = s, upFrom = s + 2;
        }
    }
};

static void oneComputer() {
    Cable c;
    c.asks(1, 0.4);
    c.send(6, frame(1, 3, directdhcp::kOurAddress));   // takes the timer's address
    c.run(200);
    CHECK(c.entries == 1 && c.entered >= 3 && c.entered <= 4);
    CHECK(c.mode.direct() && c.left < 0);
    // One that asks for its old address first, then for any.
    Cable old;
    old.send(0.5, frame(1, 3));
    old.asks(1, 2.5);
    old.run(20);
    CHECK(old.entered >= 3 && old.entered <= 4);
    // Asked once, or twice in a moment: not known to be unanswered.
    Cable quick;
    quick.send(0.5, frame(1, 1));
    quick.send(0.6, frame(1, 1));
    quick.run(40);
    CHECK(quick.entered > 15 && quick.entered <= 16);
}

static void fixedAddress() {
    Cable c;
    for (int i = 0; i < 40; ++i) c.send(i, frame(1, 0));
    c.run(60);
    CHECK(c.entries == 1 && c.entered > 15 && c.entered <= 16);
    Cable silent;
    silent.run(60);
    CHECK(silent.entered > 15 && silent.entered <= 16);
}

static void twoComputers() {
    Cable c;
    c.asks(1, 0.4);
    c.asks(2, 0.9);
    c.run(100);
    CHECK(c.entries == 1 && c.entered > 15 && c.entered <= 16);
    CHECK(c.mode.direct());   // no server there: they get addresses, as after any 15 s
    // The second comes later: the guess ends at once, and the 15 s count anew.
    Cable all;
    all.asks(1, 0.4);
    all.send(30.2, frame(2, 0));
    all.run(100);
    CHECK(all.left >= 30 && all.left <= 30.5);
    CHECK(all.entries == 2 && all.entered > all.left + 15);
}

// A network whose DHCP server first answers after 76 s.
static void slowNetwork() {
    // The router is heard from the start: 15 s, as before.
    Cable heardEarly;
    heardEarly.asks(1, 0.4);
    heardEarly.send(1, frame(9, 0));
    heardEarly.leaseFrom = 76;
    heardEarly.run(300);
    CHECK(heardEarly.entered > 15 && heardEarly.left >= 76 && heardEarly.left <= 76.5);
    CHECK(heardEarly.entries == 1 && !heardEarly.mode.direct());
    // It is heard only once it has started: the timer stops then, not when
    // the server answers, and is a client when it does.
    Cable router;
    router.asks(1, 0.4);
    router.send(70, frame(9, 0));
    router.leaseFrom = 76;
    router.run(300);
    CHECK(router.left >= 70 && router.left <= 70.5);
    CHECK(router.entries == 1 && !router.mode.direct());
}

static void network() {
    // Another device takes an address from a server the timer has not heard.
    Cable c;
    c.send(0.5, frame(1, 1));
    c.send(0.8, frame(1, 3, kRouterIp));
    c.run(100);
    CHECK(c.entries == 0 && c.mode.otherServerSeen());
    // The server's answer to another device, to everyone.
    Cable offer;
    offer.asks(1, 0.4, 2);
    offer.send(2.2, frame(9, 2, kRouterIp));
    offer.run(100);
    CHECK(offer.entries == 0);
    // The cable goes from the computer to a network faster than it counts as out.
    Cable moved;
    moved.asks(1, 0.4, 20);
    moved.out = 20, moved.in = 22;
    moved.send(23, frame(9, 0));
    moved.leaseFrom = 24;
    moved.run(100);
    CHECK(moved.left >= 23 && moved.left <= 24 && moved.entries == 1);
    // From a network to one computer: what was heard before is forgotten.
    Cable back;
    back.send(1, frame(8, 0));
    back.send(2, frame(9, 2, kRouterIp));
    back.out = 30, back.in = 40;
    back.asks(1, 40.4);
    back.run(100);
    CHECK(back.entries == 1 && back.entered >= 43 && back.entered <= 44.5);
}

static void frames() {
    // Its own frames are no other device's.
    Listener l;
    auto f = frame(1, 1);
    memcpy(&f[6], kOurs, 6);
    l.frame(f.data(), f.size(), kOurs, 0);
    l.frame(f.data(), f.size(), kOurs, 5 * kS);
    CHECK(!l.aloneAndUnanswered() && !l.several());
    // Cut short anywhere, in a block of just that size: no reading past it.
    for (auto whole : {frame(1, 1), frame(1, 3, kRouterIp), frame(9, 2, kRouterIp)})
        for (size_t n = 0; n < whole.size(); ++n) {
            Listener cut;
            const std::vector<uint8_t> part(whole.begin(), whole.begin() + (long)n);
            cut.frame(part.data(), n, kOurs, 0);
            if (n < 14 + 28 + 240) CHECK(!cut.server());
        }
    // A fragment, IPv6 and TCP are not DHCP.
    for (int i = 0; i < 3; ++i) {
        auto g = frame(9, 2, kRouterIp);
        if (i == 0) g[14 + 7] = 1;
        if (i == 1) g[12] = 0x86, g[13] = 0xDD;
        if (i == 2) g[14 + 9] = 6;
        Listener other;
        other.frame(g.data(), g.size(), kOurs, 0);
        CHECK(!other.server());
    }
}

int main() {
    oneComputer();
    fixedAddress();
    twoComputers();
    slowNetwork();
    network();
    frames();
    directCable();
    slowServer();
    leaseMeansNetwork();
    packets();
    printf("direct DHCP: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
