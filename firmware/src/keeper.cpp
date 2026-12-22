#include "keeper.h"

#include <string.h>

#include "third_party/monocypher/monocypher.h"

namespace pairing {

void Keeper::hold(const Record& r) {
    kept_ = r;
    is_ = Is::Paired;
    sealed_.pair(kept_.pair, random_);
}

void Keeper::begin(const uint8_t* record, size_t n) {
    Record r;
    if (!n) return;
    if (read(record, n, r) && r.id == id_) hold(r);
    else is_ = Is::Damaged;
    crypto_wipe(&r, sizeof r);
}

Keeper::Got Keeper::open(const uint8_t* in, size_t n, uint8_t* out, size_t* m, No no, uint32_t nowMs) {
    *m = 0;
    lorapkt::Packet p;
    if (lorapkt::decode(in, n, p) && p.type >= lorapkt::kTypePairFind && p.type <= lorapkt::kTypePairNo) {
        const bool paired = is_ == Is::Paired;
        // Opened long enough for an exchange is long enough for its Add.
        const bool lastStep = exchange_.shown() && p.type == lorapkt::kTypePairAdd;
        if (no == No::None && is_ != Is::Unpaired && !openLeftMs(nowMs) && !lastStep) no = No::Paired;
        switch (exchange_.hear(p, paired ? &kept_.pair : nullptr, no, nowMs)) {
        case Timer::Event::Store: {
            Record r;
            r.pair = exchange_.pair();
            r.id = id_;
            r.channel = exchange_.channel();
            uint8_t record[kRecordBytes];
            write(r, record);
            const bool ok = r.channel < kChannels && store_.save(record, sizeof record);
            if (ok) hold(r), open_ = tried_ = false;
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
    switch (sealed_.open(in, n, out, m)) {
    case seal::Timer::Got::Packet: return Got::Packet;
    case seal::Timer::Got::Answer: return Got::Send;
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
    const size_t n = exchange_.send(nowMs, out, cap, &e);
    if (e == Timer::Event::Abandoned) tried_ = true, triedMs_ = nowMs;
    if (tried_ && nowMs - triedMs_ >= kTriedMs) tried_ = false;
    if (open_ && !openLeftMs(nowMs) && !exchange_.busy()) open_ = false;
    return n;
}

uint8_t Keeper::channel(bool updating, uint32_t nowMs) const {
    if (updating || is_ != Is::Paired || openLeftMs(nowMs) || exchange_.busy()) return 0;
    return kept_.channel;
}

bool Keeper::forget() {
    if (!store_.erase()) return false;
    crypto_wipe(&kept_, sizeof kept_);
    kept_.channel = 0;
    sealed_.unpair();
    exchange_.forget();
    is_ = Is::Unpaired;
    open_ = tried_ = false;
    return true;
}

Keeper::Look Keeper::look(uint32_t nowMs) const {
    if (exchange_.shown()) return Look::Row;
    if (tried_) return Look::Tried;
    return openLeftMs(nowMs) ? Look::Open : Look::None;
}

}  // namespace pairing
