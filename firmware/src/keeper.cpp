#include "keeper.h"

#include <stdio.h>
#include <string.h>

#include <initializer_list>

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

void Keeper::hold(Slot slot, const Record& r) {
    Holder& h = holders_[(unsigned)slot];
    h.clear();
    h.record = r;
    h.sealed.pair(r.pair, random_, slot == Slot::Borrower ? seal::kBorrowed : 0);
    if (slot == Slot::Owner) is_ = Is::Owned, kept_ = false;
    else lent_ = true, callForMs_ = 0;
    leaving_ = false;
}

void Keeper::begin(const Stored& owner, const Stored& borrower) {
    for (Slot slot : {Slot::Owner, Slot::Borrower}) {
        const Stored& s = slot == Slot::Owner ? owner : borrower;
        Record r;
        if (s.n && read(s.record, s.n, r) && r.id == id_) {
            hold(slot, r);
            Holder& h = holders_[(unsigned)slot];
            if (goodName(s.name)) snprintf(h.name, sizeof h.name, "%s", s.name);
        } else if (s.n && slot == Slot::Owner) {
            is_ = Is::Damaged;   // a borrower's is only a loan over
        }
        crypto_wipe(&r, sizeof r);
    }
    if (is_ == Is::Owned && owner.kept) kept_ = true, holders_[0].sealed.says(seal::kKept);
    if (lent_ && is_ == Is::Unowned) {   // nobody could take it back
        store_.erase(Slot::Borrower);
        drop();
    }
}

void Keeper::pairing(const lorapkt::Packet& p, No no, uint32_t nowMs) {
    // Its owner's base station may not know yet that it is the owner.
    if (lent_ && is_ == Is::Owned && exchange_.confirm(p, holders_[0].record.pair, holders_[0].record.channel, nowMs)) return;
    const bool owned = lent_ || is_ == Is::Damaged || (is_ == Is::Owned && !leaving_), opened = open_ && (exchange_.busy() || openLeftMs(nowMs));   // one begun may end
    // A search is not worth a pass of its owner's.
    if (owned && !opened && no == No::Round) return;
    if (owned && !opened) no = No::Paired;
    if (opened && no == No::Dark) no = No::None;   // the page shows the row
    const Holder& h = user();
    const bool held = paired() && !leaving_;
    switch (exchange_.hear(p, held ? &h.record.pair : nullptr, h.record.channel, owned, owned ? holders_[0].name : "", no, opened ? kRowPageMs : kRowMs, nowMs)) {
    case Timer::Event::Store: {
        const Slot slot = owned ? Slot::Borrower : Slot::Owner;
        Record r;
        r.pair = exchange_.pair();
        r.id = id_;
        r.channel = exchange_.channel();
        uint8_t record[kRecordBytes];
        write(r, record);
        const bool ok = r.channel < kChannels && store_.save(slot, record, sizeof record);
        if (ok) hold(slot, r), tried_ = open_ = false, ++made_;
        exchange_.stored(ok, nowMs);
        crypto_wipe(&r, sizeof r);
        crypto_wipe(record, sizeof record);
        break;
    }
    case Timer::Event::Abandoned: tried_ = true, triedMs_ = nowMs; break;
    case Timer::Event::Row:
    case Timer::Event::None: break;
    }
}

Keeper::Got Keeper::open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, No no, bool updating, uint32_t nowMs) {
    *m = 0;
    lorapkt::Packet p;
    if (lorapkt::decode(in, n, p) && p.type >= lorapkt::kTypePairFind && p.type <= lorapkt::kTypePairCancel) {
        pairing(p, no, nowMs);
        return Got::Nothing;
    }
    if (!paired()) {
        if (is_ == Is::Damaged || n > sx::kMaxPayload) return Got::Nothing;
        memcpy(out, in, n);
        *m = n;
        return Got::Packet;
    }
    toOwner_ = false;
    Got got = user().open(in, n, out, m, updating, nowMs);
    if (got != Got::Nothing || !lent_ || is_ != Is::Owned) return got;
    got = holders_[0].open(in, n, out, m, updating, nowMs);
    if (got == Got::Nothing) return got;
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
    const size_t n = exchange_.send(nowMs, out, cap, &e);
    if (e == Timer::Event::Abandoned) tried_ = true, triedMs_ = nowMs;
    if (tried_ && nowMs - triedMs_ >= kTriedMs) tried_ = false;
    if (open_ && !exchange_.busy() && nowMs - openMs_ >= kOpenMs) open_ = false;
    return n;
}

uint8_t Keeper::channel(bool updating, uint32_t nowMs) {
    if (updating || !paired() || open_) return 0;
    const uint8_t here = user().record.channel;
    if (!lent_ || is_ != Is::Owned || holders_[0].record.channel == here) return here;
    if (nowMs - callMs_ >= kCallEveryMs) callMs_ = nowMs, callForMs_ = kCallMs;
    if (nowMs - callMs_ >= callForMs_) callForMs_ = 0;
    return callForMs_ ? holders_[0].record.channel : here;
}

// The pair in use is over: without it the timer is its owner's again, or nobody's.
void Keeper::drop() {
    user().clear();
    if (lent_) lent_ = false;
    else is_ = Is::Unowned, kept_ = false;
    exchange_.forget();
    leaving_ = toOwner_ = false;
}

bool Keeper::leave(uint32_t nowMs) {
    if (leaving_) return true;
    if (!paired() || !store_.erase(lent_ ? Slot::Borrower : Slot::Owner)) return false;
    leaving_ = true, leaveMs_ = nowMs;
    return true;
}

bool Keeper::takeBack() {
    if (!lent_) return true;
    if (!leaving_ && !store_.erase(Slot::Borrower)) return false;
    drop();
    return true;
}

bool Keeper::move(uint8_t channel) {
    if (is_ != Is::Owned || lent_ || leaving_ || !channel || channel >= kChannels) return false;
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

bool Keeper::keep() {
    if (is_ != Is::Owned || (leaving_ && !lent_)) return false;
    if (kept_) return true;
    if (!store_.keep()) return false;
    holders_[0].sealed.says(seal::kKept);   // the base station hears it now, not after the next start
    return kept_ = true;
}

bool Keeper::remove() {
    if (!mayRemove()) return false;
    // The borrower's first: without an owner nobody could take it back.
    if (lent_ && !takeBack()) return false;
    if (!store_.erase(Slot::Owner)) return false;
    drop();
    return true;
}

bool Keeper::setName(const char* name) {
    if (!paired() || leaving_ || !goodName(name)) return false;
    Holder& h = user();
    if (!strcmp(name, h.name)) return true;
    if (!store_.saveName(lent_ ? Slot::Borrower : Slot::Owner, name)) return false;
    snprintf(h.name, sizeof h.name, "%s", name);
    return true;
}

Keeper::Look Keeper::look(uint32_t nowMs) const {
    if (exchange_.rowLeftMs(nowMs)) return Look::Row;
    if (tried_) return Look::Tried;
    return openLeftMs(nowMs) ? Look::Open : Look::None;
}

}  // namespace pairing
