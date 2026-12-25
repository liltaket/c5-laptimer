#include "ota_device.h"

#include <stdlib.h>
#include <string.h>

#include "gate_link.h"

namespace ota {
namespace {

bool between(State s, State a, State b) { return (uint8_t)s >= (uint8_t)a && (uint8_t)s <= (uint8_t)b; }

}  // namespace

Device::Device(Platform& p, const uint8_t (&key)[kPublicKeyBytes]) : p_(p), key_(key) {
    p_.running(id_, version_, &onTrial_);
    for (auto& h : held_) h.store(0);
}

Device::~Device() { free(ring_); }

bool Device::SlotSink::write(const uint8_t* p, size_t n) {
    d_.hash_.add(p, n);
    return d_.p_.slotWrite(p, n);
}

void Device::fail(Error e) {
    if ((State)state_.load() == State::Failed) return;
    error_.store((uint8_t)e);
    state_.store((uint8_t)State::Failed);
}

void Device::heard(uint32_t nowMs, bool fastPacket) {
    heardMs_ = nowMs;
    if (fastPacket && fastOn_) fastMs_ = nowMs;
}

bool Device::startUpdate(const uint8_t* raw, uint32_t nowMs) {
    Manifest m;
    if (!decode(raw, kManifestBytes, m) || !ota::verify(raw, key_)) return false;
    manifest_ = m;
    updateMode_ = true;
    heardMs_ = nowMs;
    taken_.store(0);
    for (auto& h : held_) h.store(0);
    hash_ = Hash();
    error_.store((uint8_t)Error::None);
    state_.store((uint8_t)State::Preparing);
    if (m.imageSize > p_.slotSize() || m.fromSize > p_.slotSize() || total() > kMaxPieces) fail(Error::TooBig);
    ring_ = (uint8_t*)malloc(kRing * kPieceBytes);
    if (!ring_) fail(Error::Memory);
    return true;
}

void Device::begin(const uint8_t* args, size_t n) {
    state_.store((uint8_t)State::Idle);
    error_.store((uint8_t)Error::None);
    Manifest m;
    if (!decode(args, n, m)) return fail(Error::BadManifest);
    if (!ota::verify(args, key_)) return fail(Error::BadSignature);
    if (onTrial_) return fail(Error::OnTrial);
    Error e = p_.mayUpdate();
    if (e != Error::None) return fail(e);
    if (m.imageSize > p_.slotSize() || m.fromSize > p_.slotSize() || pieces(m.payloadSize) > kMaxPieces)
        return fail(Error::TooBig);
    if (m.kind == Kind::Delta && memcmp(m.fromId, id_, kIdBytes)) return fail(Error::WrongFrom);
    if (!p_.keepManifest(args)) return fail(Error::Flash);
    manifest_ = m;
    state_.store((uint8_t)State::Restarting);
    restarting_ = true;
    p_.restart(true);
}

void Device::command(uint8_t cmd, const uint8_t* args, size_t n, uint32_t nowMs) {
    heard(nowMs, false);
    // An image on trial may have been kept since (online, boot_policy.h).
    if (onTrial_ && !updateMode_) p_.running(id_, version_, &onTrial_);
    State s = (State)state_.load();
    switch (cmd) {
    case gate::kCmdOtaBegin:
        if (!updateMode_ && !restarting_) begin(args, n);
        break;
    case gate::kCmdOtaFast: {
        if (!updateMode_ || !between(s, State::Ready, State::Receiving)) break;
        air::Modulation m;
        if (!fastArgs(args, n, &m)) return fail(Error::BadModulation);
        fastMod_ = m;
        fastOn_ = true;
        fastMs_ = nowMs;
        break;
    }
    case gate::kCmdOtaCommit:
        if (!updateMode_ || s != State::Done || restarting_) break;
        if (!p_.slotActivate()) return fail(Error::Flash);
        state_.store((uint8_t)State::Committing);
        restarting_ = true;
        p_.restart(false);
        break;
    case gate::kCmdOtaAbort:
        if (updateMode_) {
            if (!restarting_) restarting_ = true, p_.restart(false);
        } else if (!restarting_) {
            state_.store((uint8_t)State::Idle);
            error_.store((uint8_t)Error::None);
        }
        break;
    case gate::kCmdOtaConfirm:
        if (!updateMode_ && onTrial_) {
            p_.confirm();
            onTrial_ = false;
            confirmed_ = true;
        }
        break;
    default:   // kCmdOtaInfo: the reply says it
        break;
    }
}

Info Device::info() const {
    Info i;
    i.state = (State)state_.load();
    i.error = (Error)error_.load();
    i.updateMode = updateMode_;
    i.onTrial = onTrial_;
    i.confirmed = confirmed_;
    i.protocol = gate::kProtocol;
    uint32_t bytes = taken_.load() * (uint32_t)kPieceBytes;
    i.done = updateMode_ ? (bytes < manifest_.payloadSize ? bytes : manifest_.payloadSize) : 0;
    memcpy(i.id, id_, kIdBytes);
    memcpy(i.version, version_, sizeof i.version);
    return i;
}

bool Device::piece(const Data& d, bool trusted, uint32_t nowMs) {
    if (updateMode_) ++heardPieces_;
    State s = (State)state_.load();
    if (!updateMode_ || !ring_ || !between(s, State::Ready, State::Receiving)) return d.ackNow;
    uint32_t t = taken_.load();
    if (d.piece < t || d.piece >= t + kRing || d.piece >= total() ||
        d.len != pieceBytes(manifest_.payloadSize, d.piece))
        return d.ackNow;
    unsigned slot = d.piece % kRing;
    if (!held_[slot].load()) {
        memcpy(ring_ + slot * kPieceBytes, d.bytes, d.len);
        pieceOf_[slot] = d.piece;
        held_[slot].store(1);
        if (trusted) heard(nowMs, true);
        uint8_t ready = (uint8_t)State::Ready;
        state_.compare_exchange_strong(ready, (uint8_t)State::Receiving);
    }
    return d.ackNow;
}

Ack Device::ack(uint16_t net, uint16_t boot) const {
    Ack a;
    a.net = net;
    a.boot = boot;
    a.state = (State)state_.load();
    a.error = (Error)error_.load();
    if (!updateMode_) return a;
    a.heard = heardPieces_;
    uint32_t t = taken_.load(), n = total();
    auto have = [&](uint32_t i) {
        unsigned slot = i % kRing;
        return i < n && i < t + kRing && held_[slot].load() && pieceOf_[slot] == i;
    };
    uint32_t next = t;
    while (next < n && have(next)) ++next;
    a.next = (uint16_t)next;
    uint32_t room = t + kRing - next;
    a.room = between(a.state, State::Ready, State::Receiving) && ring_ ? (uint8_t)(room > 255 ? 255 : room) : 0;
    for (unsigned k = 0; k < kAckBits; ++k)
        if (have(next + k)) a.bits |= 1u << k;
    return a;
}

bool Device::fast(air::Modulation* m) const {
    if (!fastOn_) return false;
    *m = fastMod_;
    return true;
}

void Device::tick(uint32_t nowMs) {
    if (!updateMode_) return;
    if (fastOn_) {
        uint32_t silent = nowMs - fastMs_;
        bool allIn = ack(0, 0).next == total();
        if (silent > kFastSilenceMs || (allIn && silent > kDoneSilenceMs)) fastOn_ = false;
    }
    if (nowMs - heardMs_ > kIdleMs && !restarting_) {
        fail(Error::Timeout);
        restarting_ = true;
        p_.restart(false);
    }
}

bool Device::work() {
    switch ((State)state_.load()) {
    case State::Preparing:
        return prepare();
    case State::Ready:
    case State::Receiving:
        return unpack();
    case State::Verifying:
        return check();
    case State::Failed:
        if (updateMode_ && !cleaned_) {   // once: let go of the slot and the inflater
            cleaned_ = true;
            unpacker_.end();
            p_.slotAbort();
        }
        return false;
    default:
        return false;
    }
}

bool Device::prepare() {
    if (!p_.slotBegin(manifest_.imageSize)) return fail(Error::Flash), false;
    if (manifest_.kind == Kind::Delta) {
        Hash h;
        uint8_t buf[512];
        for (uint32_t at = 0; at < manifest_.fromSize; at += sizeof buf) {
            uint32_t n = manifest_.fromSize - at < sizeof buf ? manifest_.fromSize - at : (uint32_t)sizeof buf;
            if (!p_.readRunning(at, buf, n)) return fail(Error::Flash), false;
            h.add(buf, n);
        }
        uint8_t got[kHashBytes];
        h.done(got);
        if (memcmp(got, manifest_.fromHash, kHashBytes)) return fail(Error::FromHash), false;
    }
    if (!unpacker_.begin(manifest_.kind, manifest_.imageSize, manifest_.fromSize, &source_, &sink_))
        return fail(unpacker_.error()), false;
    uint8_t preparing = (uint8_t)State::Preparing;
    state_.compare_exchange_strong(preparing, (uint8_t)State::Ready);
    return false;
}

bool Device::unpack() {
    const uint32_t n = total();
    for (int k = 0; k < 4; ++k) {
        uint32_t t = taken_.load();
        if (t == n) break;
        unsigned slot = t % kRing;
        if (!held_[slot].load()) return false;
        if (pieceOf_[slot] != t) {
            // One already unpacked, sent again, that piece() took just as it
            // became so: it would keep this piece out for good.
            held_[slot].store(0);
            return false;
        }
        size_t len = pieceBytes(manifest_.payloadSize, t);
        if (!unpacker_.feed(ring_ + slot * kPieceBytes, len, t + 1 == n)) return fail(unpacker_.error()), false;
        // In this order: piece() takes none that is taken, and would fill a
        // free slot with this one again.
        taken_.store(t + 1);
        held_[slot].store(0);
    }
    if (taken_.load() < n) return true;
    state_.store((uint8_t)State::Verifying);
    return true;
}

bool Device::check() {
    if (!unpacker_.complete()) return fail(Error::Size), false;
    unpacker_.end();
    uint8_t got[kHashBytes];
    hash_.done(got);
    if (memcmp(got, manifest_.imageHash, kHashBytes)) return fail(Error::Hash), false;
    if (!p_.slotFinish()) return fail(Error::Image), false;
    state_.store((uint8_t)State::Done);
    return false;
}

}  // namespace ota
