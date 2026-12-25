// Sealed packets: what a paired timer and base station say to each other
// (lora_packet.h, gate_link.h, ota_proto.h), so that nobody else can say it
// and nothing said before counts again. Not secret: others can read it.
//
// A layer below both ends' link code, which sees the same packets as an
// unpaired pair sends. On the air a sealed packet differs in
//
//   the version    kVersion, so older firmware drops it
//   the sequence   the sender's counter in this session
//   the net        the pair's own, the first two bytes of every body
//   the end        kTagBytes more: HMAC-SHA-512 over all before it, cut
//
// A pair has a key (kKeyBytes) that both ends keep. Each session has two
// keys of its own, one for each direction, made from the pair's key and 8
// random bytes from each end, which a hello each way carries:
//
//   kTypeHello      base -> timer: net (2), what it can do (1, 0 so far),
//                   its random bytes (8), tag (8)
//   kTypeHelloBack  timer -> base: the same from the timer, which says there
//                   what the pair is to it (kBorrowed, kKept); the tag covers the
//                   base station's random bytes as well
//   kTypeHelloAsk   timer -> base: net (2), tag (8), which covers the tag of
//                   the poll it answers: a timer without a session cannot
//                   open it
//
// The base station starts a session when it starts, when the timer asks,
// after long silence, and well before the counter runs out. The timer keeps the old one until the first
// good packet of the new, so a hello replayed by somebody changes nothing.
// It ends the session after some silence (keeper.h): a command it missed,
// recorded by somebody, must not come in much later.
//
// The counter only goes up. A reply carries the counter of the poll it
// answers, and only the reply to the last poll is taken, once. The acks of
// an update, which answer no poll, count for themselves.
//
// An update's pieces have the version and the net but no tag, for their
// room: the image is signed (ota_manifest.h), so a false one can spoil an
// update but install nothing.
//
// No ESP-IDF here: test/test_seal.cpp; the base station builds it too.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "lora_packet.h"

namespace seal {

constexpr uint8_t kVersion = 2;
constexpr size_t kKeyBytes = 32, kNonceBytes = 8, kTagBytes = 4, kHelloTagBytes = 8;
constexpr size_t kHelloBytes = lorapkt::kHeader + 2 + 1 + kNonceBytes + kHelloTagBytes;   // on the air
constexpr size_t kAskBytes = lorapkt::kHeader + 2 + kHelloTagBytes;
// A new session from here on, long before the last number: an update's fast
// mode, where none can start, uses a few hundred.
constexpr uint16_t kRenewAt = 60000;

// In the timer's hello: this pair is a guest's (keeper.h); older base stations
// need not ask for the owner to be kept; it can be only its owner's, and is.
constexpr uint8_t kBorrowed = 1, kKept = 2, kCanOnlyOwn = 4, kOnlyOwn = 8;

struct Pair {
    uint16_t net = 0;
    uint8_t key[kKeyBytes] = {};
};

// Fills out with n random bytes nobody can guess, or does not return.
using Random = void (*)(uint8_t* out, size_t n);

// One session's keys.
struct Session {
    bool on = false;
    uint8_t down[kKeyBytes], up[kKeyBytes];   // base -> timer, timer -> base
};

// Whether packets of this type have a tag.
bool tagged(uint8_t type);
// Key material from a secret and what goes with it (HKDF, SHA-512).
void derive(uint8_t* out, size_t n, const uint8_t* secret, size_t secretBytes, const uint8_t* salt, size_t saltBytes,
            const char* info);

// Both ends: the packets as the link code has them (in, version
// lorapkt::kVersion) to and from the air's. out has room for
// sx::kMaxPayload bytes and may not be in.
class Base {
public:
    // linkNet: the net the link code uses, whatever the pair's.
    explicit Base(uint16_t linkNet) : linkNet_(linkNet) {}
    ~Base() { unpair(); }
    void pair(const Pair& p, Random random);
    void unpair();
    bool paired() const { return paired_; }
    // Whether a hello must come first. One may at any time: the session goes
    // on until it is answered.
    bool needsHello() const { return !session_.on || counter_ >= kRenewAt; }
    size_t hello(uint8_t* out, size_t cap);
    // A packet for the timer, sealed: its size, or 0 (no session, no room).
    size_t close(const uint8_t* in, size_t n, uint8_t* out, size_t cap);
    enum class Got : uint8_t { Nothing, Packet, Session, Ask };
    // Packet: one from the timer, its size in *m. Session: a hello answered.
    // Ask: the timer has no session, and this one is over.
    Got open(const uint8_t* in, size_t n, uint8_t* out, size_t* m);
    // What the timer's last hello said (kBorrowed, kKept).
    uint8_t said() const { return said_; }

private:
    uint16_t linkNet_;
    Pair pair_;
    Random random_ = nullptr;
    uint8_t said_ = 0;
    bool paired_ = false, asked_ = false, polled_ = false;
    uint8_t nonce_[kNonceBytes] = {};   // of the hello not answered yet
    uint8_t pollTag_[kTagBytes] = {};   // of the last poll
    Session session_;
    uint16_t counter_ = 0;   // of the last packet sent; polled_: a reply to it may come
    uint16_t acks_ = 0;      // of the last ack taken
};

class Timer {
public:
    explicit Timer(uint16_t linkNet) : linkNet_(linkNet) {}
    ~Timer() { unpair(); }
    void pair(const Pair& p, Random random, uint8_t says = 0);
    void unpair();
    // From the next session on, which starts once the last packet is replied to.
    void says(uint8_t says);
    bool paired() const { return paired_; }
    bool inSession() const { return session_.on; }
    // Nothing more is taken in the session there is; the base station is asked for another.
    void endSession();
    enum class Got : uint8_t { Nothing, Packet, Answer };
    // Packet: one from the base station, its size in *m. Answer: out holds
    // what to send back as it is (*m bytes): to a hello, or asking for one.
    Got open(const uint8_t* in, size_t n, uint8_t* out, size_t* m);
    // A reply to the last packet opened, or an ack, sealed: its size, or 0.
    size_t close(const uint8_t* in, size_t n, uint8_t* out, size_t cap);

private:
    uint16_t linkNet_;
    Pair pair_;
    Random random_ = nullptr;
    uint8_t says_ = 0;
    bool paired_ = false, renew_ = false;
    Session session_, next_;   // next_: said hello, no packet of it yet
    uint16_t counter_ = 0;     // of the last packet taken
    uint16_t acks_ = 0;        // of the last ack sent
};

}  // namespace seal
