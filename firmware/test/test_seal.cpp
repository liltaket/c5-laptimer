// Sealed packets (src/seal.cpp): both ends against each other, and against
// somebody who hears everything and sends what they like.
#include <initializer_list>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "gate_link.h"
#include "ota_proto.h"
#include "seal.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using Bytes = std::vector<uint8_t>;
static uint32_t x = 2463534242u;
static void rnd(uint8_t* out, size_t n) {
    while (n--) x ^= x << 13, x ^= x >> 17, x ^= x << 5, *out++ = (uint8_t)x;
}

static seal::Pair pairOf(uint16_t net, uint8_t first = 0) {
    seal::Pair p;
    p.net = net;
    for (size_t i = 0; i < sizeof p.key; ++i) p.key[i] = (uint8_t)(first + i);
    return p;
}
static Bytes packet(uint8_t type, size_t extra = 10) {
    uint8_t body[lorapkt::kMaxBody], out[sx::kMaxPayload];
    for (size_t i = 0; i < sizeof body; ++i) body[i] = (uint8_t)(i * 7);
    body[0] = (uint8_t)gate::kDefaultNet, body[1] = gate::kDefaultNet >> 8;
    size_t n = lorapkt::encode(type, 0, body, 2 + extra, out, sizeof out);
    CHECK(n);
    return Bytes(out, out + n);
}
template <class End>
static Bytes closeAt(End& e, const Bytes& in) {
    uint8_t out[sx::kMaxPayload];
    return Bytes(out, out + e.close(in.data(), in.size(), out, sizeof out));
}
// What the end makes of a packet: the link code's packet, or nothing. Its
// sequence is the session's counter, here 0 as packet() makes them.
template <class End>
static Bytes openAt(End& e, const Bytes& in) {
    uint8_t out[sx::kMaxPayload];
    size_t m = 0;
    if (e.open(in.data(), in.size(), out, &m) != End::Got::Packet) return Bytes();
    CHECK(m > 5 && out[3] == in[3] && out[4] == in[4]);
    out[3] = out[4] = 0;
    return Bytes(out, out + m);
}
static Bytes hello(seal::Base& b) {
    uint8_t out[sx::kMaxPayload];
    size_t n = b.hello(out, sizeof out);
    CHECK(n == seal::kHelloBytes);
    return Bytes(out, out + n);
}
static Bytes answer(seal::Timer& t, const Bytes& h) {
    uint8_t out[sx::kMaxPayload];
    size_t m = 0;
    return t.open(h.data(), h.size(), out, &m) == seal::Timer::Got::Answer ? Bytes(out, out + m) : Bytes();
}
static bool begins(seal::Base& b, const Bytes& back) {
    uint8_t out[sx::kMaxPayload];
    size_t m;
    return b.open(back.data(), back.size(), out, &m) == seal::Base::Got::Session;
}

struct Two {
    seal::Base b{gate::kDefaultNet};
    seal::Timer t{gate::kDefaultNet};
    explicit Two(bool session = true, uint16_t net = 0x1234, uint8_t key = 0) {
        b.pair(pairOf(net, key), rnd);
        t.pair(pairOf(net, key), rnd);
        if (session) CHECK(begins(b, answer(t, hello(b))));
    }
};
static const Bytes poll = packet(lorapkt::kTypeGatePoll), status = packet(lorapkt::kTypeGateStatus, 51);

// Every packet of the link comes out as it went in, and the reply only once.
static void through() {
    Two p(false);
    CHECK(p.b.needsHello() && closeAt(p.b, poll).empty() && closeAt(p.t, status).empty());
    CHECK(begins(p.b, answer(p.t, hello(p.b))) && !p.b.needsHello());
    for (int i = 0; i < 1000; ++i) {
        Bytes down = closeAt(p.b, poll);
        CHECK(down.size() == poll.size() + seal::kTagBytes && down[1] == seal::kVersion && down[6] == 0x34);
        CHECK(openAt(p.t, down) == poll);
        lorapkt::Packet plain;
        CHECK(!lorapkt::decode(down.data(), down.size(), plain));   // older firmware drops it
        for (uint8_t type : {lorapkt::kTypeGateStatus, lorapkt::kTypeGatePasses, lorapkt::kTypeGateOta}) {
            if (type != lorapkt::kTypeGateStatus && i % 3) continue;
            CHECK(openAt(p.t, down).empty());   // the same poll again
            Bytes reply = packet(type, 20), up = closeAt(p.t, reply);
            CHECK(openAt(p.b, up) == (type == lorapkt::kTypeGateStatus ? reply : Bytes()));   // one reply a poll
            CHECK(openAt(p.b, up).empty());
        }
    }
    // An update's: the ack request, the ack, and a full piece without a tag.
    Bytes ask = packet(lorapkt::kTypeOtaAckReq, 2), ack = packet(lorapkt::kTypeOtaAck, 13);
    Bytes piece = packet(lorapkt::kTypeOtaData, lorapkt::kMaxBody - 2);
    CHECK(openAt(p.t, closeAt(p.b, ask)) == ask);
    Bytes first = closeAt(p.t, ack), second = closeAt(p.t, ack);
    CHECK(openAt(p.b, first) == ack && openAt(p.b, second) == ack);
    CHECK(openAt(p.b, first).empty() && openAt(p.b, second).empty());
    Bytes air = closeAt(p.b, piece);
    CHECK(air.size() == sx::kMaxPayload && openAt(p.t, air) == piece && openAt(p.t, air) == piece);
    // One byte too many for a tag.
    CHECK(closeAt(p.b, packet(lorapkt::kTypeGatePoll, lorapkt::kMaxBody - 2 - seal::kTagBytes)).size() == sx::kMaxPayload);
    CHECK(closeAt(p.b, packet(lorapkt::kTypeGatePoll, lorapkt::kMaxBody - 1 - seal::kTagBytes)).empty());
}

// Any bit changed, any length cut, another pair's, or unsealed: nothing.
static void foreign() {
    Two p, other(true, 0x1234, 1), far(true, 0x4321);
    Bytes down = closeAt(p.b, poll);
    CHECK(openAt(other.t, down).empty() && openAt(far.t, down).empty());
    CHECK(openAt(p.t, closeAt(other.b, poll)).empty() && openAt(p.t, poll).empty());
    for (size_t i = 0; i < down.size(); ++i)
        for (int b = 0; b < 8; ++b) {
            Bytes bad = down;
            bad[i] ^= (uint8_t)(1 << b);
            CHECK(openAt(p.t, bad).empty());
        }
    for (size_t n = 0; n < down.size(); ++n) {
        Bytes cut(down.begin(), down.begin() + n);
        CHECK(openAt(p.t, cut).empty());
        if (n >= lorapkt::kHeader) {
            cut[5] = (uint8_t)(n - lorapkt::kHeader);
            CHECK(openAt(p.t, cut).empty());
        }
    }
    CHECK(openAt(p.t, down) == poll);   // still good after all that
    Bytes up = closeAt(p.t, status);
    for (size_t i = 0; i < up.size(); ++i) {
        Bytes bad = up;
        bad[i] ^= 0x10;
        CHECK(openAt(p.b, bad).empty());
    }
    CHECK(openAt(p.b, down).empty() && openAt(p.t, up).empty());   // sent back to its sender
    CHECK(openAt(p.b, up) == status);
    uint8_t junk[sx::kMaxPayload], out[sx::kMaxPayload];
    for (int i = 0; i < 20000; ++i) {
        size_t n = i % (sizeof junk + 1), m;
        rnd(junk, n);
        if (n > 8 && i % 2) junk[0] = lorapkt::kMagic, junk[1] = seal::kVersion, junk[5] = (uint8_t)(n - 6), junk[6] = 0x34, junk[7] = 0x12;
        if (n > 2 && junk[2] == lorapkt::kTypeOtaData) continue;
        CHECK(p.t.open(junk, n, out, &m) == seal::Timer::Got::Nothing && p.b.open(junk, n, out, &m) == seal::Base::Got::Nothing);
    }
}

// A hello heard before, or the timer's answer to it, starts nothing.
static void replayedHello() {
    Two p(false);
    Bytes h1 = hello(p.b), back1 = answer(p.t, h1);
    CHECK(begins(p.b, back1) && !begins(p.b, back1));
    Bytes old = closeAt(p.b, poll);
    CHECK(openAt(p.t, old) == poll);
    // Somebody sends the hello again: answered, but the session goes on.
    Bytes back = answer(p.t, h1);
    CHECK(!back.empty() && back != back1 && !begins(p.b, back));
    CHECK(openAt(p.t, closeAt(p.b, poll)) == poll && openAt(p.b, closeAt(p.t, status)) == status);
    CHECK(openAt(p.t, old).empty());
    // The timer starts again: its old packets, and its base station's, are worth nothing.
    Bytes lastDown = closeAt(p.b, poll);
    seal::Timer again{gate::kDefaultNet};
    again.pair(pairOf(0x1234), rnd);
    CHECK(openAt(again, lastDown).empty());
    // It asks for a hello, once for each poll, and only the last one's counts.
    auto asks = [&](const Bytes& at) {
        uint8_t out[sx::kMaxPayload];
        size_t m;
        return p.b.open(at.data(), at.size(), out, &m) == seal::Base::Got::Ask;
    };
    Bytes ask1 = answer(again, lastDown), next = closeAt(p.b, poll), ask2 = answer(again, next);
    CHECK(ask1.size() == seal::kAskBytes && ask2.size() == seal::kAskBytes && ask1 != ask2 && !asks(ask1));
    for (size_t i = 0; i < ask2.size(); ++i) {
        Bytes bad = ask2;
        bad[i] ^= 0x20;
        CHECK(!asks(bad));
    }
    CHECK(answer(again, closeAt(p.b, packet(lorapkt::kTypeOtaAckReq, 2))).empty());   // only a poll has room for an answer
    Bytes last = closeAt(p.b, poll), ask3 = answer(again, last);
    CHECK(!asks(ask2) && asks(ask3) && !asks(ask3) && p.b.needsHello() && closeAt(p.b, poll).empty());
    CHECK(!answer(again, h1).empty() && openAt(again, old).empty() && openAt(again, lastDown).empty());
    // An old hello said again does not keep it from asking.
    seal::Base before{gate::kDefaultNet};
    before.pair(pairOf(0x1234), rnd);
    CHECK(begins(before, answer(p.t, hello(before))));
    CHECK(answer(again, closeAt(before, poll)).size() == seal::kAskBytes);
    // Nor does one that has ended its session take what it missed.
    const Bytes missed = closeAt(before, poll);
    p.t.endSession();
    CHECK(openAt(p.t, missed).empty() && answer(p.t, missed).size() == seal::kAskBytes);
    // So does the base station: the answer to an old hello is not to its own.
    seal::Base anew{gate::kDefaultNet};
    anew.pair(pairOf(0x1234), rnd);
    CHECK(!begins(anew, back1));
    Bytes h2 = hello(anew);
    CHECK(!begins(anew, back1) && !begins(anew, answer(again, h1)));
    Bytes back2 = answer(again, h2);
    for (size_t i = 0; i < h2.size(); ++i) {
        Bytes bad = h2, badBack = back2;
        bad[i] ^= 1, badBack[i] ^= 1;
        CHECK(answer(again, bad).empty() && !begins(anew, badBack));
    }
    CHECK(begins(anew, back2) && openAt(again, closeAt(anew, poll)) == poll);
}

// A new session: the timer keeps the old until it hears the new, then drops it.
static void renewed() {
    Two p;
    for (unsigned i = 1; i <= seal::kRenewAt; ++i) {
        CHECK(!p.b.needsHello());
        Bytes down = closeAt(p.b, poll);
        if (i % 997 == 0) CHECK(openAt(p.t, down) == poll);
    }
    CHECK(p.b.needsHello());
    // Never found: the counter ends, and nothing is sent twice under one number.
    unsigned more = 0;
    while (!closeAt(p.b, poll).empty()) ++more;
    CHECK(more == 0xFFFFu - seal::kRenewAt);
    Two q;
    Bytes before = closeAt(q.b, poll), later = closeAt(q.b, poll);
    CHECK(openAt(q.t, before) == poll);
    CHECK(begins(q.b, answer(q.t, hello(q.b))));
    CHECK(openAt(q.t, later) == poll);          // the old one until then
    Bytes fresh = closeAt(q.b, poll);
    CHECK(openAt(q.t, fresh) == poll && openAt(q.t, later).empty() && openAt(q.t, fresh).empty());
    // It says something new of itself: the reply to that still goes, and the next poll asks for a session.
    q.t.says(seal::kOnlyOwn);
    CHECK(openAt(q.b, closeAt(q.t, status)) == status && !(q.b.said() & seal::kOnlyOwn));
    CHECK(openAt(q.t, closeAt(q.b, poll)).empty() && !q.t.inSession());
    CHECK(begins(q.b, answer(q.t, hello(q.b))) && q.b.said() & seal::kOnlyOwn);
}

// The format, against Python's hmac and hashlib (the numbers below).
static void vector() {
    static uint8_t next;
    next = 0xA0;
    auto count = [](uint8_t* out, size_t n) { while (n--) *out++ = next++; };
    seal::Base b{gate::kDefaultNet};
    seal::Timer t{gate::kDefaultNet};
    b.pair(pairOf(0x1234), count);
    t.pair(pairOf(0x1234), count);
    Bytes h = hello(b), back = answer(t, h);
    CHECK(begins(b, back));
    Bytes down = closeAt(b, poll);
    CHECK(openAt(t, down) == poll);
    Bytes up = closeAt(t, packet(lorapkt::kTypeGateIdle, 4));
    auto tail = [](const Bytes& v, size_t n) {
        char text[17] = "";
        for (size_t i = 0; i < n; ++i) snprintf(text + 2 * i, 3, "%02x", v[v.size() - n + i]);
        return Bytes(text, text + 2 * n);
    };
    auto is = [](const Bytes& v, const char* want) {
        bool ok = Bytes(want, want + strlen(want)) == v;
        if (!ok) printf("  %s, not %.*s\n", want, (int)v.size(), (const char*)v.data());
        return ok;
    };
    CHECK(is(tail(h, 8), "dea6e1b8df496995"));
    CHECK(is(tail(back, 8), "2b2e303628ff72dd"));
    CHECK(is(tail(down, 4), "97f55037"));
    CHECK(is(tail(up, 4), "66c2c757"));
}

int main() {
    through();
    foreign();
    replayedHello();
    renewed();
    vector();
    printf("test_seal: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
