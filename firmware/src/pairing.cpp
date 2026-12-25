#include "pairing.h"

#include <stdio.h>
#include <string.h>

#include "bytes.h"
#include "gate_link.h"
#include "lora_air.h"
#include "third_party/monocypher/monocypher-ed25519.h"
#include "third_party/monocypher/monocypher.h"

namespace pairing {
namespace {

using namespace bytes;

constexpr size_t kId = 4, kKey = 32, kTag = 8;
constexpr uint8_t kOwned = 0x80;   // beside the No in kTypePairHere
constexpr size_t kMore = 6;        // after the name in it: 0, the No with these two (Use), Use::flewS and Use::net
constexpr uint8_t kGuestNow = 0x80, kGuestBefore = 0x40;
constexpr uint32_t kReplyMs = 8;   // the base station's modem listens again
// A timer shows its row as it answers; the base station has the answer so much later.
uint32_t rowHeardMs() {
    return kReplyMs + (air::airtimeUs(air::kModulation, lorapkt::kHeader + kId + 1 + kTag) + 500) / 1000;
}

void hashOf(const uint8_t (&key)[kKey], uint8_t (&out)[kKey]) {
    uint8_t whole[64];
    crypto_sha512(whole, key, sizeof key);
    memcpy(out, whole, sizeof out);
}

// The tag of a packet about a pair, by whoever holds its key. more: what
// else the packet says, the channel or a row's seconds.
void tagOf(uint8_t type, uint32_t id, uint8_t more, const uint8_t (&key)[seal::kKeyBytes], uint8_t (&out)[kTag]) {
    uint8_t what[] = {'c', '5', ' ', 'p', 'a', 'i', 'r', type, 0, 0, 0, 0, more}, whole[64];
    put32(what + 8, id);
    crypto_sha512_hmac(whole, key, sizeof key, what, sizeof what);
    memcpy(out, whole, sizeof out);
    crypto_wipe(whole, sizeof whole);
}

bool same(const uint8_t* a, const uint8_t* b, size_t n) {
    uint8_t d = 0;
    for (size_t i = 0; i < n; ++i) d |= a[i] ^ b[i];
    return !d;
}

// Key, net and row from the shared secret and all that was said. False for a
// key that makes the secret known to all.
bool agree(uint32_t id, const uint8_t (&secret)[kKey], const uint8_t (&theirs)[kKey], const uint8_t (&base)[kKey],
           const uint8_t (&timer)[kKey], Result& out) {
    uint8_t shared[kKey], said[kId + 2 * kKey], salt[64], made[seal::kKeyBytes + 2 + 1];
    static const uint8_t kZero[kKey] = {};
    crypto_x25519(shared, secret, theirs);
    if (same(shared, kZero, sizeof shared)) return false;
    put32(said, id);
    memcpy(said + kId, base, kKey);
    memcpy(said + kId + kKey, timer, kKey);
    crypto_sha512(salt, said, sizeof said);
    seal::derive(made, sizeof made, shared, sizeof shared, salt, sizeof salt, "c5 gate pair");
    memcpy(out.pair.key, made, seal::kKeyBytes);
    out.pair.net = (uint16_t)(made[seal::kKeyBytes] | made[seal::kKeyBytes + 1] << 8);
    out.row = row(made[seal::kKeyBytes + 2]);
    crypto_wipe(shared, sizeof shared);
    crypto_wipe(made, sizeof made);
    return true;
}

No noOf(uint8_t said) { return said <= (uint8_t)kLastNo ? (No)said : No::Storage; }

bool isFor(const lorapkt::Packet& p, uint8_t type, size_t size, uint32_t id) {
    return p.type == type && p.len == size && get32(p.body) == id;
}

}  // namespace

Row row(uint8_t n) {
    static_assert(kRows == 1u << 2 * kColours);
    Row r;
    for (unsigned i = 0; i < kColours; ++i) r.at[i] = (Colour)(n >> 2 * i & 3);
    return r;
}

void text(const Row& r, char (&out)[kRowText]) {
    // Each colour with its quotes and a comma: kRowText has room for the longest.
    static const char* const kNames[] = {"red", "yellow", "blue", "white"};
    size_t n = 0;
    for (unsigned i = 0; i < kColours; ++i)
        n += (size_t)snprintf(out + n, sizeof out - n, "%c\"%s\"", i ? ',' : '[', kNames[(unsigned)r.at[i]]);
    snprintf(out + n, sizeof out - n, "]");
}

bool goodName(const char* name) {
    if (strnlen(name, kOwnerBytes + 1) > kOwnerBytes) return false;
    for (; *name; ++name)
        if ((uint8_t)*name < 0x20 || *name == 0x7F || *name == '"' || *name == '\\' || *name == '&') return false;
    return true;
}

// ---- the timer's end ---------------------------------------------------------

void Timer::forget() {
    crypto_wipe(secret_, sizeof secret_);
    crypto_wipe(&result_.pair, sizeof result_.pair);
    step_ = Step::Idle;
}

void Timer::say(uint8_t type, const uint8_t* body, size_t n, uint32_t atMs) {
    answerLen_ = lorapkt::encode(type, 0, body, n, answer_, sizeof answer_);
    atMs_ = atMs;
}

void Timer::sayTagged(uint8_t type, uint8_t what, const uint8_t (&key)[seal::kKeyBytes], uint32_t atMs) {
    uint8_t body[kId + 1 + kTag], tag[kTag];
    put32(body, id_);
    body[kId] = what;
    tagOf(type, id_, what, key, tag);
    memcpy(body + kId + 1, tag, kTag);
    say(type, body, sizeof body, atMs);
}

bool Timer::confirm(const lorapkt::Packet& p, const seal::Pair& kept, uint8_t channel, uint32_t nowMs) {
    uint8_t tag[kTag];
    if (!isFor(p, lorapkt::kTypePairAdd, kId + 1 + kTag, id_) || p.body[kId] != channel) return false;
    tagOf(p.type, id_, channel, kept.key, tag);
    if (!same(tag, p.body + kId + 1, kTag)) return false;
    sayTagged(lorapkt::kTypePairDone, channel, kept.key, nowMs + kReplyMs);
    return true;
}

Timer::Event Timer::hear(const lorapkt::Packet& p, const Asked& asked, uint32_t nowMs) {
    No no = asked.no;
    uint8_t body[kId + kKey];
    put32(body, id_);
    if (p.type == lorapkt::kTypePairFind) {
        // body: rooms (1), then the numbers heard already
        if (!p.len || p.len % kId != 1 || !p.body[0]) return Event::None;
        for (size_t at = 1; at < p.len; at += kId)
            if (get32(p.body + at) == id_) return Event::None;
        if (nowMs - hereMs_ < kHereMs) return Event::None;
        hereMs_ = nowMs;
        uint8_t r;
        random_(&r, 1);
        if (no == No::None) no = busy() ? No::Busy : wait(nowMs);
        // An older base station cannot be its guest: to that one it is somebody's.
        body[kId] = asked.owned ? (uint8_t)No::Paired | kOwned : (uint8_t)no;
        // Its end is where an older base station has room for a name, so a long one is cut, between two characters.
        size_t name = strnlen(asked.owner, kOwnerBytes);
        static_assert(kId + 1 + kOwnerBytes <= sizeof body);
        if (name > kOwnerBytes - kMore)
            for (name = kOwnerBytes - kMore; name && ((uint8_t)asked.owner[name] & 0xC0) == 0x80; --name) {}
        memcpy(body + kId + 1, asked.owner, name);
        uint8_t* more = body + kId + 1 + name;
        more[0] = 0, more[1] = (uint8_t)no | (asked.use.guest ? kGuestNow : 0) | (asked.use.hadGuest ? kGuestBefore : 0);
        more[2] = (uint8_t)asked.use.flewS, more[3] = (uint8_t)(asked.use.flewS >> 8);
        more[4] = (uint8_t)asked.use.net, more[5] = (uint8_t)(asked.use.net >> 8);
        say(lorapkt::kTypePairHere, body, kId + 1 + name + kMore, nowMs + kReplyMs + r % (p.body[0] < kAnswers ? p.body[0] : kAnswers) * kAnswerMs);
        return Event::None;
    }
    if (p.len < kId || get32(p.body) != id_) return Event::None;
    if (isFor(p, lorapkt::kTypePairAdd, kId + 1 + kTag, id_)) {
        // The pair of the row, or the one held: said again, its answer was lost.
        const uint8_t channel = p.body[kId];
        uint8_t tag[kTag];
        if (step_ == Step::Shown && (asked.owned || nowMs - shownMs_ >= kTurnMs)) {   // nobody can have compared it before
            tagOf(p.type, id_, channel, result_.pair.key, tag);
            if (same(tag, p.body + kId + 1, kTag)) {
                channel_ = channel;
                // The row has been seen: no matter if it could be shown no more.
                if (no == No::None || no == No::Dark) return Event::Store;
                body[kId] = (uint8_t)no;
                say(lorapkt::kTypePairNo, body, kId + 1, nowMs + kReplyMs);
                return Event::None;
            }
        }
        if (asked.kept) confirm(p, *asked.kept, asked.keptChannel, nowMs);
        return Event::None;
    }
    if (isFor(p, lorapkt::kTypePairStart, kId + kKey, id_)) {
        // Another's while one goes on: that one is somebody's who may be
        // comparing the row, and its Add must not find another.
        if (no == No::None) no = !busy() ? wait(nowMs) : same(hash_, p.body + kId, kKey) ? No::None : No::Busy;
        if (no != No::None) {
            body[kId] = (uint8_t)no;
            say(lorapkt::kTypePairNo, body, kId + 1, nowMs + kReplyMs);
            return Event::None;
        }
        if (step_ == Step::Idle) {
            // Every one started counts, whatever becomes of it.
            if (nowMs - startMs_ < nextMs_) return Event::None;
            startMs_ = nowMs;
            nextMs_ = asked.owned ? kEveryMs : kUnseenMs;
            memcpy(hash_, p.body + kId, kKey);
            random_(secret_, sizeof secret_);
            crypto_x25519_public_key(public_, secret_);
            step_ = Step::Keyed;
        }
        memcpy(body + kId, public_, kKey);
        say(lorapkt::kTypePairKey, body, kId + kKey, nowMs + kReplyMs);
        return Event::None;
    }
    if (step_ == Step::Shown && isFor(p, lorapkt::kTypePairCancel, kId + kTag, id_)) {
        uint8_t tag[kTag];
        tagOf(p.type, id_, 0, result_.pair.key, tag);
        if (!same(tag, p.body + kId, kTag)) return Event::None;
        if (nowMs - shownMs_ >= kTurnMs) nextMs_ = kEveryMs;
        forget();
        return Event::Abandoned;
    }
    if (step_ != Step::Idle && isFor(p, lorapkt::kTypePairOpen, kId + kKey, id_)) {
        uint8_t theirs[kKey], hash[kKey];
        memcpy(theirs, p.body + kId, kKey);
        hashOf(theirs, hash);
        if (!same(hash, hash_, kKey)) return Event::None;
        const bool first = step_ == Step::Keyed;
        if (first) {
            if (!agree(id_, secret_, theirs, theirs, public_, result_)) return Event::None;
            crypto_wipe(secret_, sizeof secret_);
            step_ = Step::Shown;
            shownMs_ = nowMs;
        }
        sayTagged(lorapkt::kTypePairRow, (uint8_t)(kRowMs / 1000), result_.pair.key, nowMs + kReplyMs);
        return first ? Event::Row : Event::None;
    }
    return Event::None;
}

void Timer::stored(bool ok, uint32_t nowMs) {
    if (ok) {
        sayTagged(lorapkt::kTypePairDone, channel_, result_.pair.key, nowMs + kReplyMs);
        nextMs_ = kEveryMs;
        forget();
        return;
    }
    uint8_t body[kId + 1];
    put32(body, id_);
    body[kId] = (uint8_t)No::Storage;
    say(lorapkt::kTypePairNo, body, sizeof body, nowMs + kReplyMs);
}

size_t Timer::send(uint32_t nowMs, uint8_t* out, size_t cap, Event* event) {
    *event = Event::None;
    if (step_ == Step::Keyed ? nowMs - startMs_ >= kExchangeMs : step_ == Step::Shown && nowMs - shownMs_ >= kRowMs + kAddMoreMs) {
        if (step_ == Step::Shown) nextMs_ = kEveryMs;
        forget();
        *event = Event::Abandoned;
    }
    if (!answerLen_ || (int32_t)(nowMs - atMs_) < 0 || answerLen_ > cap) return 0;
    const size_t n = answerLen_;
    memcpy(out, answer_, n);
    answerLen_ = 0;
    return n;
}

// ---- the base station's end ------------------------------------------------

void Base::wipe() {
    crypto_wipe(secret_, sizeof secret_);
    crypto_wipe(&result_.pair, sizeof result_.pair);
    keyed_ = false;
}

// The timer may show its row: it is told, with the exchange's key.
void Base::leave() {
    if (!keyed_ || (state_ != State::Exchanging && state_ != State::Row)) return;
    static_assert(sizeof cancel_ == kId + kTag);
    uint8_t tag[kTag];
    tagOf(lorapkt::kTypePairCancel, id_, 0, result_.pair.key, tag);
    put32(cancel_, id_);
    memcpy(cancel_ + kId, tag, kTag);
    cancels_ = kCancels;
    leaving_ = true;
}

void Base::stop() {
    leave();
    wipe();
    to(State::Idle);
    why_ = Why::None;
    no_ = No::None;
}

void Base::fail(Why why) {
    leave();
    wipe();
    to(State::Failed);
    why_ = why;
}

void Base::find(uint32_t nowMs, uint8_t on) {
    stop();
    on_ = on;
    foundCount_ = older_ = olderAsks_ = 0;
    startMs_ = nowMs;
    to(State::Finding);
}

void Base::start(uint32_t id, uint8_t on, uint32_t nowMs) {
    stop();
    id_ = id;
    on_ = on;
    startMs_ = nowMs;
    random_(secret_, sizeof secret_);
    crypto_x25519_public_key(public_, secret_);
    to(State::Exchanging);
}

// It may be somebody's from now on, whatever the search heard.
void Base::adding() {
    for (unsigned i = 0; i < foundCount_; ++i)
        if (found_[i].id == id_) found_[i].owned = true, found_[i].no = No::Paired;
    to(State::Adding);
}

// So that these never keep in step with somebody's polls, or with another one
// that asks for the same timer, and meet them all.
uint32_t Base::spread() {
    uint8_t more;
    random_(&more, 1);
    return 2 * more;
}

bool Base::add(uint8_t channel, uint32_t nowMs) {
    if (!rowLeftMs(nowMs)) return false;
    channel_ = channel;
    adding();
    return true;
}

void Base::resume(const seal::Pair& p, uint32_t id, uint8_t channel, uint32_t nowMs) {
    stop();
    result_.pair = p;
    id_ = id;
    on_ = 0;
    channel_ = channel;
    startMs_ = nowMs;
    adding();
}

uint8_t Base::channel(uint32_t nowMs) const {
    if (state_ == State::Idle && !leaving_) return 0;
    if (leaving_ || (state_ != State::Finding && state_ != State::Adding)) return on_;
    if (awaits(nowMs)) return at_;   // stays for the answer
    if (asksOlder_) return 0;        // where such a timer is
    if (state_ == State::Adding) return sends_ / kAddTurns % 2 ? channel_ : on_;
    if (on_) return on_;
    return sends_ % 2 ? (uint8_t)(1 + sends_ / 2 % (kChannels - 1)) : 0;
}

void Base::overheard(uint32_t nowMs) {
    busy_ |= (uint8_t)(1u << channel(nowMs));
    // On a pair's channel, and asked once only: twice then, before the others.
    if (state_ != State::Finding || !awaits(nowMs) || !at_ || twice_ || second_) return;
    --sends_;
    second_ = true;
}

void Base::sent(uint32_t nowMs, uint32_t waitMs, bool again) {
    at_ = channel(nowMs);
    sending_ = true, left_ = false;
    sentMs_ = nowMs, waitMs_ = waitMs;
    sends_ += !leaving_ && !again;
    second_ = twice_;
    twice_ = again;
}

size_t Base::poll(uint32_t nowMs, uint8_t* out, size_t cap) {
    if (state_ == State::Row && nowMs - rowMs_ >= rowForMs_) fail(Why::Late);
    if (state_ == State::Exchanging && nowMs - startMs_ >= kTryMs) fail(Why::Silent);
    if (leaving_) {
        if (awaits(nowMs)) return 0;
        const size_t size = cancels_ ? lorapkt::encode(lorapkt::kTypePairCancel, 0, cancel_, sizeof cancel_, out, cap) : 0;
        if (size) {
            --cancels_;
            sent(nowMs, kCancelMs);
            return size;
        }
        leaving_ = sending_ = false;
    }
    if (state_ != State::Finding && state_ != State::Exchanging && state_ != State::Adding) return 0;
    if (awaits(nowMs)) return 0;
    if (state_ == State::Finding && on_ && sends_) {
        to(State::Idle);
        return 0;
    }
    if (state_ == State::Finding && nowMs - startMs_ >= kFindMs) {
        asksOlder_ = olderAsks_++ < kOlderAsks && !older();
        if (!asksOlder_) {
            to(State::Idle);
            return 0;
        }
        gate::Poll q;
        gate::askOlder(q);
        const size_t size = gate::encodePoll(q, 0, out, cap);
        if (size) sent(nowMs, air::airtimeUs(air::kModulation, gate::kSlotsBytes) / 1000 + kReplyMs + spread());
        return size;
    }
    uint8_t body[kId + kKey], type;   // the longest
    static_assert(1 + kFound * kId <= sizeof body && kId + 1 + kTag <= sizeof body);
    size_t n = kId;
    put32(body, id_);
    uint32_t waitMs = kReplyMs;
    if (state_ == State::Finding) {
        type = lorapkt::kTypePairFind;
        body[0] = kAnswers;
        for (unsigned i = 0; i < foundCount_; ++i) put32(body + 1 + kId * i, found_[i].id);
        n = 1 + kId * foundCount_;
        waitMs = kAnswers * kAnswerMs + kReplyMs - kAnswerMs + spread();
    } else if (state_ == State::Adding) {
        type = lorapkt::kTypePairAdd;
        uint8_t tag[kTag];
        body[n++] = channel_;
        tagOf(type, id_, channel_, result_.pair.key, tag);
        memcpy(body + n, tag, kTag);
        n += kTag;
    } else if (!keyed_) {
        type = lorapkt::kTypePairStart;
        uint8_t hash[kKey];
        hashOf(public_, hash);
        memcpy(body + n, hash, kKey);
        n += kKey;
    } else {
        type = lorapkt::kTypePairOpen;
        memcpy(body + n, public_, kKey);
        n += kKey;
    }
    const size_t size = lorapkt::encode(type, 0, body, n, out, cap);
    const uint8_t on = channel(nowMs);
    const bool again = twice(on);
    if (!again && state_ == State::Finding) busy_ &= (uint8_t)~(1u << on);   // heard anew
    if (state_ == State::Exchanging) waitMs += spread();
    if (size) sent(nowMs, !again ? waitMs : state_ == State::Finding ? kTwiceMs : kAnswerIsMs, again);
    return size;
}

void Base::received(const lorapkt::Packet& p, float rssi, uint32_t nowMs) {
    if (leaving_) return;   // an answer in the exchange given up
    if (state_ == State::Finding) {
        gate::Reply r;
        // What a timer answers somebody else near is seldom about the seats.
        if (asksOlder_ && sending_ && p.type == lorapkt::kTypeGateSlots && gate::decodeReply(p, r) && r.net == gate::kDefaultNet) {
            ++older_;
            sending_ = false;
            return;
        }
        if (p.type != lorapkt::kTypePairHere || p.len < kId + 1 || p.len > kId + 1 + kOwnerBytes) return;
        const uint32_t id = get32(p.body);
        for (unsigned i = 0; i < foundCount_; ++i)
            if (found_[i].id == id) return;
        if (foundCount_ == kFound) {   // no room for one weaker than all of them
            if (rssi <= found_[kFound - 1].rssi) return;
            --foundCount_;
        }
        unsigned at = foundCount_++;   // the strongest first
        for (; at && found_[at - 1].rssi < rssi; --at) found_[at] = found_[at - 1];
        found_[at].id = id;
        found_[at].owned = p.body[kId] & kOwned;
        found_[at].no = noOf(p.body[kId] & ~kOwned);
        found_[at].rssi = rssi;
        found_[at].channel = channel(nowMs);
        const uint8_t* text = p.body + kId + 1;
        const size_t room = p.len - kId - 1, name = strnlen((const char*)text, room);
        memcpy(found_[at].owner, text, name);
        found_[at].owner[name] = 0;
        found_[at].guests = room >= name + kMore;
        found_[at].use = Use();
        if (found_[at].guests) {
            const uint8_t is = text[name + 1];
            found_[at].no = noOf(is & (uint8_t)~(kGuestNow | kGuestBefore));
            found_[at].use = {(is & kGuestNow) != 0, (is & kGuestBefore) != 0, (uint16_t)(text[name + 2] | text[name + 3] << 8), (uint16_t)(text[name + 4] | text[name + 5] << 8)};
        }
        if (!goodName(found_[at].owner)) found_[at].owner[0] = 0;
        return;
    }
    if (state_ != State::Exchanging && state_ != State::Adding) return;
    if (isFor(p, lorapkt::kTypePairNo, kId + 1, id_)) {
        // It does not say to whom. Of two that ask at the same time the one
        // whose exchange goes on is told the same as the other: only that one
        // hears it again.
        const No no = noOf(p.body[kId]);
        if (state_ == State::Exchanging && no == No::Busy && (keyed_ || !yielded_)) {
            yielded_ = true;
            waitMs_ += kYieldMs + spread();
            return;
        }
        no_ = no;
        if (state_ == State::Exchanging) fail(Why::Refused);
        return;   // a pair to add stays pending: a round ends
    }
    if (state_ == State::Exchanging) {
        // Another one asks for it too: that one goes on first.
        if (p.len >= kId && get32(p.body) == id_ && (p.type == lorapkt::kTypePairStart || p.type == lorapkt::kTypePairOpen) && waitMs_ < kYieldMs) waitMs_ += kYieldMs + spread();
        if (isFor(p, lorapkt::kTypePairKey, kId + kKey, id_)) {
            if (keyed_) {
                // One key for one hash. A second one is somebody else's.
                if (!same(theirs_, p.body + kId, kKey)) fail(Why::Changed);
                return;
            }
            memcpy(theirs_, p.body + kId, kKey);
            if (!agree(id_, secret_, theirs_, public_, theirs_, result_)) return fail(Why::Changed);
            keyed_ = true;
            sending_ = twice_ = false;
        } else if (keyed_ && isFor(p, lorapkt::kTypePairRow, kId + 1 + kTag, id_)) {
            uint8_t tag[kTag];
            tagOf(p.type, id_, p.body[kId], result_.pair.key, tag);
            // With somebody in between both ends still show rows, to be
            // compared; this only tells that the timer shows its own.
            if (!same(tag, p.body + kId + 1, kTag)) {
                // Another one's, who asked at the same time: so was the key taken for this one's.
                keyed_ = false;   // nothing to cancel
                no_ = No::Busy;
                return fail(Why::Refused);
            }
            crypto_wipe(secret_, sizeof secret_);
            rowMs_ = nowMs - rowHeardMs();
            rowForMs_ = p.body[kId] * 1000u;
            to(State::Row);
        }
        return;
    }
    if (isFor(p, lorapkt::kTypePairDone, kId + 1 + kTag, id_) && p.body[kId] == channel_) {
        uint8_t tag[kTag];
        tagOf(p.type, id_, channel_, result_.pair.key, tag);
        if (!same(tag, p.body + kId + 1, kTag)) return;
        to(State::Added);
    }
}

}  // namespace pairing
