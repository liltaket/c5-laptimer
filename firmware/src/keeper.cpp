#include "keeper.h"

#include <stdio.h>
#include <string.h>

#include "third_party/monocypher/monocypher.h"

namespace pairing {

void Keeper::Holder::clear() {
    crypto_wipe(&record, sizeof record);
    record.channel = 0;
    name[0] = 0;
    sealed.unpair();
}

Keeper::Got Keeper::Holder::open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, bool updating, uint32_t nowMs) {
    // Not in update mode: its fast part has long stretches without a tag,
    // and no way to start a session.
    if (!updating && nowMs - heardMs >= kSessionMs) sealed.endSession();
    switch (sealed.open(in, n, out, m)) {
    case seal::Timer::Got::Packet:
        if (seal::tagged(in[2])) heardMs = nowMs;
        return Got::Packet;
    case seal::Timer::Got::Answer:
        // One that only renews a session does not count: it may be an old
        // one said again, to keep the session alive.
        if (in[2] == lorapkt::kTypeHello && !sealed.inSession()) heardMs = nowMs;
        return Got::Send;
    case seal::Timer::Got::Nothing: break;
    }
    return Got::Nothing;
}

void Keeper::hold(bool guest, const Record& r, uint32_t nowMs) {
    Holder& h = holders_[guest];
    h.clear();
    h.record = r;
    h.heardMs = nowMs;
    // To an owner's base station from before guests: its timer's page offers
    // nothing any more that it should ask them to press.
    h.sealed.pair(r.pair, random_, guest ? seal::kBorrowed : seal::kKept);
    heard(guest);
    if (guest) guest_ = true, back_ = false, callForMs_ = 0;
    else is_ = Is::Owned;
    leaving_ = false;
}

void Keeper::begin(const Stored& s) {
    Record r;
    if (s.n && read(s.record, s.n, r) && r.id == id_) {
        hold(false, r, 0);
        if (goodName(s.name)) snprintf(holders_[0].name, sizeof holders_[0].name, "%s", s.name);
    } else if (s.n) {
        is_ = Is::Damaged;
    }
    crypto_wipe(&r, sizeof r);
}

No Keeper::against(const Now& now, uint32_t* waitMs) const {
    *waitMs = 0;
    if (is_ == Is::Unowned || (is_ == Is::Owned && leaving_ && !guest_)) return now.no;
    if (is_ == Is::Damaged) return No::Paired;
    if (now.no != No::None && now.no != No::Dark) return now.no;   // no row needs to be seen
    if (guest_) return back_ ? No::Paired : alone_[1] ? No::None : No::Guest;
    if (!alone_[0]) return No::Paired;
    if (now.quietMs >= kQuietMs) return No::None;
    *waitMs = kQuietMs - now.quietMs;
    return No::Flown;
}

void Keeper::pairing(const lorapkt::Packet& p, const Now& now, uint32_t nowMs) {
    // Its owner's base station may not know yet that it is the owner.
    if (guest_ && exchange_.confirm(p, holders_[0].record.pair, holders_[0].record.channel, nowMs)) return;
    const bool owned = guest_ || is_ == Is::Damaged || (is_ == Is::Owned && !leaving_);
    // A search is not worth a pass of its owner's.
    if (owned && now.no == No::Round) return;
    Timer::Asked asked;
    asked.no = against(now, &asked.waitMs);
    asked.owned = owned;
    asked.owner = owned ? holders_[0].name : "";
    const Holder& h = user();
    if (paired() && !leaving_) asked.kept = &h.record.pair, asked.keptChannel = h.record.channel;
    switch (exchange_.hear(p, asked, nowMs)) {
    case Timer::Event::Store: {
        Record r;
        r.pair = exchange_.pair();
        r.id = id_;
        r.channel = exchange_.channel();
        bool ok = r.channel < kChannels;
        if (!owned && ok) {
            uint8_t record[kRecordBytes];
            write(r, record);
            ok = store_.save(record, sizeof record);
            crypto_wipe(record, sizeof record);
        }
        if (ok) hold(owned, r, nowMs), tried_ = false, ++made_;
        exchange_.stored(ok, nowMs);
        crypto_wipe(&r, sizeof r);
        break;
    }
    case Timer::Event::Abandoned: tried_ = !owned, triedMs_ = nowMs; break;
    case Timer::Event::Row:
    case Timer::Event::None: break;
    }
}

Keeper::Got Keeper::open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, const Now& now, uint32_t nowMs) {
    *m = 0;
    lorapkt::Packet p;
    if (lorapkt::decode(in, n, p) && p.type >= lorapkt::kTypePairFind && p.type <= lorapkt::kTypePairCancel) {
        pairing(p, now, nowMs);
        return Got::Nothing;
    }
    if (!paired()) {
        if (is_ == Is::Damaged || n > sx::kMaxPayload) return Got::Nothing;
        memcpy(out, in, n);
        *m = n;
        return Got::Packet;
    }
    toOwner_ = false;
    Got got = user().open(in, n, out, m, now.updating, nowMs);
    if (user().heardMs == nowMs && got != Got::Nothing) heard(guest_);
    if (got != Got::Nothing || !guest_) return got;
    got = holders_[0].open(in, n, out, m, now.updating, nowMs);
    if (got == Got::Nothing) return got;
    if (holders_[0].heardMs == nowMs) heard(0);
    toOwner_ = true;
    if (got == Got::Packet) return Got::Call;
    if (in[2] == lorapkt::kTypeHello && callForMs_ == kCallMs) callForMs_ = nowMs - callMs_ + kCallMoreMs;
    return got;
}

size_t Keeper::close(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    if (toOwner_) callForMs_ = 0;   // told
    if (paired()) return (toOwner_ ? holders_[0] : user()).sealed.close(in, n, out, cap);
    if (is_ == Is::Damaged || n > cap) return 0;
    memcpy(out, in, n);
    return n;
}

size_t Keeper::send(uint32_t nowMs, uint8_t* out, size_t cap) {
    Timer::Event e;
    if (leaving_ && nowMs - leaveMs_ >= kLeaveMs) drop();
    for (unsigned k = 0; k < 2; ++k) {
        const uint32_t silentMs = nowMs - holders_[k].heardMs;
        if (silentMs >= kAloneMs) alone_[k] = true;
        if (silentMs >= kGuestGoneMs) gone_[k] = true;
    }
    const size_t n = exchange_.send(nowMs, out, cap, &e);
    if (e == Timer::Event::Abandoned) tried_ = is_ == Is::Unowned, triedMs_ = nowMs;
    if (tried_ && nowMs - triedMs_ >= kTriedMs) tried_ = false;
    return n;
}

uint8_t Keeper::channel(bool updating, uint32_t nowMs) {
    if (updating || !paired()) return 0;
    const uint8_t here = user().record.channel;
    // Back: it stays to tell its guest.
    if (!guest_ || back_ || holders_[0].record.channel == here) return here;
    if (nowMs - callMs_ >= kCallEveryMs) callMs_ = nowMs, callForMs_ = kCallMs;
    if (nowMs - callMs_ >= callForMs_) callForMs_ = 0;
    return callForMs_ ? holders_[0].record.channel : here;
}

// The pair in use is over: without it the timer is its owner's again, or nobody's.
void Keeper::drop() {
    user().clear();
    if (guest_) guest_ = back_ = false;
    else is_ = Is::Unowned;
    exchange_.forget();
    leaving_ = toOwner_ = false;
}

bool Keeper::leave(uint32_t nowMs) {
    if (leaving_) return true;
    if (!paired() || (!guest_ && !store_.erase())) return false;
    leaving_ = true, leaveMs_ = nowMs;
    return true;
}

bool Keeper::move(uint8_t channel) {
    if (is_ != Is::Owned || guest_ || leaving_ || !channel || channel >= kChannels) return false;
    Holder& h = holders_[0];
    if (h.record.channel == channel) return true;
    const uint8_t was = h.record.channel;
    h.record.channel = channel;
    uint8_t record[kRecordBytes];
    write(h.record, record);
    const bool ok = store_.move(record, sizeof record);
    crypto_wipe(record, sizeof record);
    if (!ok) h.record.channel = was;
    return ok;
}

bool Keeper::remove() {
    if (is_ == Is::Unowned || !store_.erase()) return false;
    endGuest();
    drop();
    return true;
}

bool Keeper::setName(const char* name) {
    if (!paired() || leaving_ || !goodName(name)) return false;
    Holder& h = user();
    if (!strcmp(name, h.name)) return true;
    if (!guest_ && !store_.saveName(name)) return false;
    snprintf(h.name, sizeof h.name, "%s", name);
    return true;
}

Keeper::Look Keeper::look(uint32_t nowMs) const {
    if (is_ == Is::Unowned || leaving_)   // a guest has nothing to compare
        if (exchange_.rowLeftMs(nowMs)) return Look::Row;
    return tried_ ? Look::Tried : Look::None;
}

}  // namespace pairing
