#include "keeper.h"

#include <stdio.h>
#include <string.h>

#include "third_party/monocypher/monocypher.h"

namespace pairing {

void Keeper::hold(const Record& r) {
    kept_ = r;
    is_ = Is::Paired;
    sealed_.pair(kept_.pair, random_);
}

void Keeper::begin(const uint8_t* record, size_t n, const char* owner, bool cold) {
    Record r;
    cold_ = cold;
    if (!n) return;
    if (read(record, n, r) && r.id == id_) hold(r);
    else is_ = Is::Damaged;
    crypto_wipe(&r, sizeof r);
    if (goodName(owner)) snprintf(owner_, sizeof owner_, "%s", owner);
}

Keeper::Got Keeper::open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, No no, bool updating, uint32_t nowMs) {
    *m = 0;
    lorapkt::Packet p;
    if (lorapkt::decode(in, n, p) && p.type >= lorapkt::kTypePairFind && p.type <= lorapkt::kTypePairCancel) {
        // A search is not worth a pass of its owner's.
        if (is_ != Is::Unpaired && no == No::Round) return Got::Nothing;
        if (is_ != Is::Unpaired) no = No::Paired;
        else if (no == No::None && !openLeftMs(nowMs)) no = No::Closed;
        switch (exchange_.hear(p, is_ == Is::Paired && !leaving_ ? &kept_.pair : nullptr, kept_.channel, owner_, no, nowMs)) {
        case Timer::Event::Store: {
            Record r;
            r.pair = exchange_.pair();
            r.id = id_;
            r.channel = exchange_.channel();
            uint8_t record[kRecordBytes];
            write(r, record);
            const bool ok = r.channel < kChannels && store_.save(record, sizeof record);
            if (ok) hold(r), tried_ = false, owner_[0] = 0;
            exchange_.stored(ok, nowMs);
            crypto_wipe(&r, sizeof r);
            crypto_wipe(record, sizeof record);
            break;
        }
        case Timer::Event::Abandoned: tried_ = true, triedMs_ = nowMs; break;
        case Timer::Event::Row:
        case Timer::Event::None: break;
        }
        return Got::Nothing;
    }
    switch (is_) {
    case Is::Damaged: return Got::Nothing;
    case Is::Unpaired:
        if (n > sx::kMaxPayload) return Got::Nothing;
        memcpy(out, in, n);
        *m = n;
        return Got::Packet;
    case Is::Paired: break;
    }
    // Not in update mode: its fast part has long stretches without a tag,
    // and no way to start a session.
    if (!updating && nowMs - heardMs_ >= kSessionMs) sealed_.endSession();
    switch (sealed_.open(in, n, out, m)) {
    case seal::Timer::Got::Packet:
        if (seal::tagged(in[2])) heardMs_ = nowMs;
        return Got::Packet;
    case seal::Timer::Got::Answer:
        // One that only renews a session does not count: it may be an old
        // one said again, to keep the session alive.
        if (in[2] == lorapkt::kTypeHello && !sealed_.inSession()) heardMs_ = nowMs;
        return Got::Send;
    case seal::Timer::Got::Nothing: break;
    }
    return Got::Nothing;
}

size_t Keeper::close(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    if (is_ == Is::Paired) return sealed_.close(in, n, out, cap);
    if (is_ == Is::Damaged || n > cap) return 0;
    memcpy(out, in, n);
    return n;
}

size_t Keeper::send(uint32_t nowMs, uint8_t* out, size_t cap) {
    Timer::Event e;
    if (leaving_ && nowMs - leaveMs_ >= kLeaveMs) drop(nowMs);
    const size_t n = exchange_.send(nowMs, out, cap, &e);
    if (e == Timer::Event::Abandoned) tried_ = true, triedMs_ = nowMs;
    if (tried_ && nowMs - triedMs_ >= kTriedMs) tried_ = false;
    if (open_ && nowMs - openMs_ >= kOpenMs) open_ = false;
    if (unlocked_ && nowMs - unlockMs_ >= kUnlockMs) unlocked_ = false;
    return n;
}

uint8_t Keeper::channel(bool updating) const { return updating || is_ != Is::Paired ? 0 : kept_.channel; }

void Keeper::plug(Plug p, uint32_t nowMs) {
    if (p == Plug::Unknown || p == plug_) return;
    const bool in = p != Plug::None;
    if (in && (plug_ == Plug::None || (plug_ == Plug::Unknown && cold_))) open_ = true, openMs_ = nowMs;
    if (p == Plug::Usb && plug_ != Plug::Unknown) {
        if (usbOnce_ && nowMs - usbMs_ < kUsbMs) {
            usbOnce_ = false;
            if (is_ != Is::Unpaired) forget(nowMs);
        } else {
            usbOnce_ = true, usbMs_ = nowMs;
        }
    }
    plug_ = p;
}

bool Keeper::forget(uint32_t nowMs) {
    if (!store_.erase()) return false;
    drop(nowMs);
    return true;
}

bool Keeper::leave(uint32_t nowMs) {
    if (leaving_) return true;
    if (is_ != Is::Paired || !store_.erase()) return false;
    leaving_ = true, leaveMs_ = nowMs;
    return true;
}

void Keeper::drop(uint32_t nowMs) {
    crypto_wipe(&kept_, sizeof kept_);
    kept_.channel = 0;
    owner_[0] = 0;
    sealed_.unpair();
    exchange_.forget();
    is_ = Is::Unpaired;
    unlocked_ = tried_ = leaving_ = false;
    open_ = true, openMs_ = nowMs;
}

bool Keeper::setOwner(const char* name) {
    if (is_ != Is::Paired || leaving_ || !goodName(name)) return false;
    if (!strcmp(name, owner_)) return true;
    if (!store_.saveOwner(name)) return false;
    snprintf(owner_, sizeof owner_, "%s", name);
    return true;
}

Keeper::Look Keeper::look(uint32_t nowMs) const {
    if (exchange_.rowLeftMs(nowMs)) return Look::Row;
    if (tried_) return Look::Tried;
    return openLeftMs(nowMs) ? Look::Open : Look::None;
}

}  // namespace pairing
