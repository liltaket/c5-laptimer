#include "seal.h"

#include <string.h>

#include "third_party/monocypher/monocypher-ed25519.h"
#include "third_party/monocypher/monocypher.h"

namespace seal {
namespace {

constexpr size_t kNet = lorapkt::kHeader, kSays = kNet + 2, kNonce = kSays + 1, kHelloTag = kNonce + kNonceBytes;
constexpr size_t kLeast = lorapkt::kHeader + 2;   // every body starts with the net
const char kHelloInfo[] = "c5 gate hello", kSessionInfo[] = "c5 gate session";

uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }

// The first size bytes of the tag of data, then of more.
void tagOf(const uint8_t (&key)[kKeyBytes], const uint8_t* data, size_t n, const uint8_t* more, size_t m, uint8_t* out,
           size_t size) {
    crypto_sha512_hmac_ctx ctx;
    uint8_t whole[64];
    crypto_sha512_hmac_init(&ctx, key, sizeof key);
    crypto_sha512_hmac_update(&ctx, data, n);
    if (m) crypto_sha512_hmac_update(&ctx, more, m);
    crypto_sha512_hmac_final(&ctx, whole);   // wipes ctx
    memcpy(out, whole, size);
    crypto_wipe(whole, sizeof whole);
}

// In a time that does not tell where they differ.
bool same(const uint8_t* a, const uint8_t* b, size_t n) {
    uint8_t d = 0;
    for (size_t i = 0; i < n; ++i) d |= a[i] ^ b[i];
    return !d;
}

void helloKey(const Pair& p, uint8_t (&out)[kKeyBytes]) {
    crypto_sha512_hkdf_expand(out, sizeof out, p.key, sizeof p.key, (const uint8_t*)kHelloInfo, sizeof kHelloInfo - 1);
}

void start(Session& s, const Pair& p, const uint8_t* base, const uint8_t* timer) {
    uint8_t salt[2 * kNonceBytes], keys[2 * kKeyBytes];
    memcpy(salt, base, kNonceBytes);
    memcpy(salt + kNonceBytes, timer, kNonceBytes);
    derive(keys, sizeof keys, p.key, sizeof p.key, salt, sizeof salt, kSessionInfo);
    memcpy(s.down, keys, kKeyBytes);
    memcpy(s.up, keys + kKeyBytes, kKeyBytes);
    crypto_wipe(keys, sizeof keys);
    s.on = true;
}

void end(Session& s) {
    crypto_wipe(&s, sizeof s);
    s.on = false;
}

// A hello either way; covered: the base station's random bytes in the timer's.
size_t hello(uint8_t type, const Pair& p, uint8_t says, const uint8_t* nonce, const uint8_t* covered, uint8_t* out, size_t cap) {
    if (cap < kHelloBytes) return 0;
    uint8_t key[kKeyBytes];
    out[0] = lorapkt::kMagic;
    out[1] = kVersion;
    out[2] = type;
    put16(out + 3, 0);
    out[5] = kHelloBytes - lorapkt::kHeader;
    put16(out + kNet, p.net);
    out[kSays] = says;
    memcpy(out + kNonce, nonce, kNonceBytes);
    helloKey(p, key);
    tagOf(key, out, kHelloTag, covered, covered ? kNonceBytes : 0, out + kHelloTag, kHelloTagBytes);
    crypto_wipe(key, sizeof key);
    return kHelloBytes;
}

bool goodHello(uint8_t type, const Pair& p, const uint8_t* in, size_t n, const uint8_t* covered) {
    if (n != kHelloBytes || in[2] != type) return false;
    uint8_t key[kKeyBytes], tag[kHelloTagBytes];
    helloKey(p, key);
    tagOf(key, in, kHelloTag, covered, covered ? kNonceBytes : 0, tag, sizeof tag);
    crypto_wipe(key, sizeof key);
    return same(tag, in + kHelloTag, sizeof tag);
}

// The timer's request for a hello, in answer to the poll with that tag.
void ask(const Pair& p, const uint8_t* pollTag, uint8_t (&out)[kAskBytes]) {
    uint8_t key[kKeyBytes];
    out[0] = lorapkt::kMagic;
    out[1] = kVersion;
    out[2] = lorapkt::kTypeHelloAsk;
    put16(out + 3, 0);
    out[5] = kAskBytes - lorapkt::kHeader;
    put16(out + kNet, p.net);
    helloKey(p, key);
    tagOf(key, out, kLeast, pollTag, kTagBytes, out + kLeast, kHelloTagBytes);
    crypto_wipe(key, sizeof key);
}

// A sealed packet of this pair, whole.
bool ours(const Pair& p, const uint8_t* in, size_t n) {
    return n >= kLeast && n <= sx::kMaxPayload && in[0] == lorapkt::kMagic && in[1] == kVersion &&
           (size_t)in[5] + lorapkt::kHeader == n && get16(in + kNet) == p.net;
}

size_t closeWith(const uint8_t (&key)[kKeyBytes], uint16_t net, uint16_t counter, const uint8_t* in, size_t n, uint8_t* out,
                 size_t cap) {
    const size_t tag = tagged(in[2]) ? kTagBytes : 0;
    if (n + tag > cap || n + tag > sx::kMaxPayload) return 0;
    memcpy(out, in, n);
    out[1] = kVersion;
    put16(out + 3, counter);
    out[5] = (uint8_t)(in[5] + tag);
    put16(out + kNet, net);
    if (tag) tagOf(key, out, n, nullptr, 0, out + n, tag);
    return n + tag;
}

bool goodTag(const uint8_t (&key)[kKeyBytes], const uint8_t* in, size_t n) {
    if (n < kLeast + kTagBytes) return false;
    uint8_t tag[kTagBytes];
    tagOf(key, in, n - kTagBytes, nullptr, 0, tag, sizeof tag);
    return same(tag, in + n - kTagBytes, sizeof tag);
}

// As the link code knows it: its own version and net, no tag.
size_t plain(const uint8_t* in, size_t n, uint16_t net, uint8_t* out) {
    if (tagged(in[2])) n -= kTagBytes;
    memcpy(out, in, n);
    out[1] = lorapkt::kVersion;
    out[5] = (uint8_t)(n - lorapkt::kHeader);
    put16(out + kNet, net);
    return n;
}

}  // namespace

bool tagged(uint8_t type) { return type != lorapkt::kTypeOtaData; }

void derive(uint8_t* out, size_t n, const uint8_t* secret, size_t secretBytes, const uint8_t* salt, size_t saltBytes,
            const char* info) {
    uint8_t prk[64];   // Monocypher's crypto_sha512_hkdf leaves this one on the stack
    crypto_sha512_hmac(prk, salt, saltBytes, secret, secretBytes);
    crypto_sha512_hkdf_expand(out, n, prk, sizeof prk, (const uint8_t*)info, strlen(info));
    crypto_wipe(prk, sizeof prk);
}

// ---- the base station's end ------------------------------------------------

void Base::pair(const Pair& p, Random random) {
    unpair();
    pair_ = p;
    random_ = random;
    paired_ = true;
}

void Base::unpair() {
    crypto_wipe(&pair_, sizeof pair_);
    end(session_);
    paired_ = asked_ = polled_ = false;
    said_ = 0;
}

size_t Base::hello(uint8_t* out, size_t cap) {
    if (!paired_) return 0;
    random_(nonce_, sizeof nonce_);
    asked_ = true;
    return seal::hello(lorapkt::kTypeHello, pair_, 0, nonce_, nullptr, out, cap);
}

size_t Base::close(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    if (!session_.on || n < kLeast) return 0;
    if (!tagged(in[2])) return closeWith(session_.down, pair_.net, 0, in, n, out, cap);
    if (counter_ == 0xFFFF) return 0;
    size_t m = closeWith(session_.down, pair_.net, (uint16_t)(counter_ + 1), in, n, out, cap);
    if (!m) return 0;
    ++counter_;
    polled_ = in[2] == lorapkt::kTypeGatePoll;
    if (polled_) memcpy(pollTag_, out + m - kTagBytes, kTagBytes);
    return m;
}

Base::Got Base::open(const uint8_t* in, size_t n, uint8_t* out, size_t* m) {
    *m = 0;
    if (!paired_ || !ours(pair_, in, n)) return Got::Nothing;
    if (in[2] == lorapkt::kTypeHelloBack) {
        if (!asked_ || !goodHello(in[2], pair_, in, n, nonce_)) return Got::Nothing;
        start(session_, pair_, nonce_, in + kNonce);
        said_ = in[kSays];
        asked_ = polled_ = false;
        counter_ = acks_ = 0;
        return Got::Session;
    }
    if (in[2] == lorapkt::kTypeHelloAsk) {
        uint8_t want[kAskBytes];
        if (!polled_ || n != sizeof want) return Got::Nothing;
        ask(pair_, pollTag_, want);
        if (!same(want, in, sizeof want)) return Got::Nothing;
        end(session_);
        polled_ = false;
        return Got::Ask;
    }
    if (!session_.on || !tagged(in[2]) || !goodTag(session_.up, in, n)) return Got::Nothing;
    const uint16_t counter = get16(in + 3);
    if (in[2] == lorapkt::kTypeOtaAck) {
        if (counter <= acks_) return Got::Nothing;
        acks_ = counter;
    } else {
        if (!polled_ || counter != counter_) return Got::Nothing;
        polled_ = false;
    }
    *m = plain(in, n, linkNet_, out);
    return Got::Packet;
}

// ---- the timer's end ---------------------------------------------------------

void Timer::pair(const Pair& p, Random random, uint8_t says) {
    unpair();
    says_ = says;
    pair_ = p;
    random_ = random;
    paired_ = true;
}

void Timer::unpair() {
    crypto_wipe(&pair_, sizeof pair_);
    endSession();
    paired_ = false;
}

void Timer::says(uint8_t says) {
    if (says != says_) says_ = says, endSession();
}

void Timer::endSession() { end(session_), end(next_); }

Timer::Got Timer::open(const uint8_t* in, size_t n, uint8_t* out, size_t* m) {
    *m = 0;
    if (!paired_ || !ours(pair_, in, n)) return Got::Nothing;
    if (in[2] == lorapkt::kTypeHello) {
        if (!goodHello(in[2], pair_, in, n, nullptr)) return Got::Nothing;
        uint8_t nonce[kNonceBytes];
        random_(nonce, sizeof nonce);
        start(next_, pair_, in + kNonce, nonce);
        *m = seal::hello(lorapkt::kTypeHelloBack, pair_, says_, nonce, in + kNonce, out, sx::kMaxPayload);
        return Got::Answer;
    }
    if (!tagged(in[2])) {
        if (!session_.on) return Got::Nothing;
    } else {
        const uint16_t counter = get16(in + 3);
        if (session_.on && goodTag(session_.down, in, n)) {
            if (counter <= counter_) return Got::Nothing;
        } else if (next_.on && counter && goodTag(next_.down, in, n)) {
            session_ = next_;
            end(next_);
            acks_ = 0;
        } else {
            // Without a session: also when a hello was heard, which may have
            // been an old one said again.
            if (session_.on || in[2] != lorapkt::kTypeGatePoll || n < kLeast + kTagBytes) return Got::Nothing;
            uint8_t request[kAskBytes];
            ask(pair_, in + n - kTagBytes, request);
            memcpy(out, request, sizeof request);
            *m = sizeof request;
            return Got::Answer;
        }
        counter_ = counter;
    }
    *m = plain(in, n, linkNet_, out);
    return Got::Packet;
}

size_t Timer::close(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    if (!session_.on || n < kLeast || !tagged(in[2])) return 0;
    if (in[2] != lorapkt::kTypeOtaAck) return closeWith(session_.up, pair_.net, counter_, in, n, out, cap);
    if (acks_ == 0xFFFF) return 0;
    size_t m = closeWith(session_.up, pair_.net, (uint16_t)(acks_ + 1), in, n, out, cap);
    if (m) ++acks_;
    return m;
}

}  // namespace seal
