#include "pairs.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../firmware/src/third_party/monocypher/monocypher.h"

namespace base {
namespace {

const char* text(pairing::No no) {
    switch (no) {
    case pairing::No::None: return nullptr;
    case pairing::No::Paired: return "it has an owner";
    case pairing::No::Round: return "a round is on";
    case pairing::No::Trial: return "it is being updated";
    case pairing::No::Storage: return "it could not store the pair";
    case pairing::No::Dark: return "its lights have no power: plug it in";
    case pairing::No::Closed: return "unplug its cable and plug it in again";
    case pairing::No::Busy: return "another base station is adding it";
    case pairing::No::Soon: return "it was just tried: again in a minute";
    }
    return "it says no";
}

}  // namespace

void Pairs::hold(const pairing::Record& r) {
    have_ = r;
    paired_ = true;
    damaged_ = common_ = expected_ = unlocked_ = false;
    ownerDue_ = true;
    ownerSent_ = false;
    link_.pair(have_.pair, random_);
}

void Pairs::begin(const uint8_t* pair, size_t n, const uint8_t* pending, size_t m, const char* owner, uint32_t nowMs) {
    if (pairing::goodName(owner)) snprintf(owner_, sizeof owner_, "%s", owner);
    pairing::Record r;
    if (n && pairing::read(pair, n, r)) hold(r);
    else damaged_ = n;
    if (m && pairing::read(pending, m, pending_)) {
        pendingKept_ = adding_ = true;
        addMs_ = nowMs;
        exchange_.resume(pending_.pair, pending_.id, pending_.channel, nowMs);
    } else if (m) {
        pendingBad_ = true;
        why_ = "a timer was being added, but its pair cannot be read: add it again";
    }
    crypto_wipe(&r, sizeof r);
}

bool Pairs::active() const {
    const State s = exchange_.state();
    return s == State::Finding || s == State::Exchanging || s == State::Row || s == State::Adding || exchange_.leaving();
}

size_t Pairs::poll(uint32_t nowMs, uint8_t* out, size_t cap) {
    follow(nowMs);
    return exchange_.poll(nowMs, out, cap);
}

bool Pairs::received(const uint8_t* data, size_t n, int rssi, uint32_t nowMs) {
    if (!active()) return false;
    if (exchange_.state() == State::Row) {
        if (listenOn_ && listenOn_ < pairing::kChannels && n && data[0] == lorapkt::kMagic) ++heard_[listenOn_];
        return true;
    }
    lorapkt::Packet p;
    if (lorapkt::decode(data, n, p)) exchange_.received(p, (float)rssi, nowMs);
    return true;
}

void Pairs::follow(uint32_t nowMs) {
    if (exchange_.state() == State::Row) {
        if (!listenOn_) {
            listenOn_ = 1, listenMs_ = nowMs;
            for (unsigned& h : heard_) h = 0;
        }
        while (listenOn_ < pairing::kChannels && nowMs - listenMs_ >= kListenMs) ++listenOn_, listenMs_ += kListenMs;
        if (wanted_ && listenOn_ == pairing::kChannels) add(nowMs);
    } else {
        listenOn_ = 0;
        wanted_ = false;
    }
    if (adding_ && exchange_.state() == State::Added) {
        uint8_t record[pairing::kRecordBytes];
        pairing::write(pending_, record);
        // Not stored: it stays pending, and is asked for again after a start.
        if (keep_.save(Slot::Pair, record, sizeof record)) keep_.save(Slot::Pending, nullptr, 0);
        else why_ = "the base station could not store the pair: it asks again after a restart";
        crypto_wipe(record, sizeof record);
        hold(pending_);
        crypto_wipe(&pending_, sizeof pending_);
        pendingKept_ = adding_ = false;
    }
    if (adding_ && nowMs - addMs_ >= kAddForMs) {
        adding_ = false;
        why_ = exchange_.refusal() != pairing::No::None ? text(exchange_.refusal()) : "the timer did not confirm it";
        exchange_.stop();
    }
    if (asked_ && !link_.waits(asked_)) {
        const bool failed = link_.failed(asked_), unpairs = asked_ == gate::kCmdUnpair;
        asked_ = 0;
        if (failed) why_ = unpairs ? "the timer did not answer: it may still hold the pair" : "the timer did not answer";
        else if (!unpairs) unlocked_ = true, unlockMs_ = nowMs;
        else if (!forget()) why_ = "the base station could not forget the pair";
    }
    if (unlocked_ && nowMs - unlockMs_ >= pairing::kUnlockMs) unlocked_ = false;
    tellOwner(nowMs);
}

// The timer keeps the name for others to see. Told after each start of this
// one as well: it may have changed while the timer was off.
void Pairs::tellOwner(uint32_t nowMs) {
    if (!paired_ || !ownerDue_ || active() || link_.waits(gate::kCmdOwner)) return;
    if (ownerSent_ && !link_.failed(gate::kCmdOwner)) {
        ownerDue_ = ownerSent_ = false;
        return;
    }
    if ((ownerSent_ && nowMs - ownerMs_ < kOwnerAgainMs) || !link_.linkUp(nowMs) || link_.raceHold()) return;
    ownerSent_ = link_.command(gate::kCmdOwner, (const uint8_t*)owner_, (uint8_t)strlen(owner_), nowMs, true);
    ownerMs_ = nowMs;
}

void Pairs::dropPending() {
    crypto_wipe(&pending_, sizeof pending_);
    pendingKept_ = pendingBad_ = false;
}

// The rows are the same and the channels listened to: the quietest one.
void Pairs::add(uint32_t nowMs) {
    uint8_t at;
    random_(&at, 1);
    uint8_t best = 0;
    for (unsigned i = 0; i < pairing::kChannels - 1; ++i) {   // from any of them, so equal ones are shared out
        const uint8_t c = (uint8_t)(1 + (at + i) % (pairing::kChannels - 1));
        if (!best || heard_[c] < heard_[best]) best = c;
    }
    wanted_ = false;
    if (!exchange_.rowLeftMs(nowMs)) return;   // too late: poll() says so
    pairing::Record made;
    made.pair = exchange_.pair();
    made.id = exchange_.id();
    made.channel = best;
    uint8_t record[pairing::kRecordBytes];
    pairing::write(made, record);
    if (keep_.save(Slot::Pending, record, sizeof record)) {
        pending_ = made;
        pendingBad_ = false;
        pendingKept_ = adding_ = true;
        addMs_ = nowMs;
        exchange_.add(best, nowMs);
    } else {
        why_ = "the base station could not store the pair";
        exchange_.stop();
    }
    crypto_wipe(&made, sizeof made);
    crypto_wipe(record, sizeof record);
}

bool Pairs::forget() {
    if (!keep_.save(Slot::Pair, nullptr, 0)) return false;
    link_.unpair();
    crypto_wipe(&have_, sizeof have_);
    paired_ = damaged_ = common_ = expected_ = unlocked_ = ownerDue_ = false;
    return true;
}

uint32_t Pairs::khz(bool fast, bool away, bool moving, uint32_t nowMs) {
    follow(nowMs);
    link_.seeking(paired_ && moving);
    if (active()) {
        if (exchange_.state() == State::Row && listenOn_ < pairing::kChannels) return khz_ = pairing::khz(listenOn_);
        return khz_ = pairing::khz(exchange_.channel(nowMs));
    }
    if (!paired_) return khz_ = pairing::khz(0);
    if (away != away_) common_ = expected_ = away_ = away;
    if (fast) return khz_ = pairing::khz(0);
    if (link_.awaiting()) return khz_;
    const unsigned silent = link_.silent();
    if (!silent) lookedFrom_ = 0, expected_ = common_;   // heard here, or not looked for yet
    if (silent < lookedFrom_) lookedFrom_ = 0;
    const unsigned polls = common_ != expected_ ? 1 : moving ? kMovingPolls : kLookPolls;
    if (silent - lookedFrom_ >= polls && (moving || !link_.linkUp(nowMs))) {
        common_ = !common_;
        lookedFrom_ = silent;
    }
    return khz_ = pairing::khz(common_ ? 0 : have_.channel);
}

const char* Pairs::act(const char* form, const char* hold, uint32_t nowMs) {
    char what[8] = "", id[9] = "";
    long alone = 0;
    formText(form, "do", what, sizeof what);
    formInt(form, "alone", &alone);
    const auto is = [&](const char* k) { return !strcmp(what, k); };
    if (is("cancel")) {
        if (alone && (pendingKept_ || pendingBad_)) {
            if (!keep_.save(Slot::Pending, nullptr, 0)) return "the base station could not store it";
            dropPending();
        }
        exchange_.stop();
        adding_ = false;
        why_ = nullptr;
        return nullptr;
    }
    if (is("owner")) {
        char name[pairing::kOwnerBytes + 1] = "";
        if (!formText(form, "name", name, sizeof name) || !pairing::goodName(name)) return "need name: 24 bytes at most, without quotes or &";
        if (!keep_.saveOwner(name)) return "the base station could not store it";
        snprintf(owner_, sizeof owner_, "%s", name);
        ownerDue_ = paired_;
        ownerSent_ = false;
        return nullptr;
    }
    if (!is("add") && !is("find") && !is("blink") && !is("forget") && !is("unlock"))
        return "need do=find, blink, add, cancel, forget, unlock or owner";
    if (hold) return hold;
    if (adding_) return "a timer is still being added";
    if (asked_) return "the timer is still being asked";
    if (is("add")) {
        if (exchange_.state() == State::Row) {
            wanted_ = true;
        } else if (pendingKept_) {
            why_ = nullptr;
            adding_ = true;
            addMs_ = nowMs;
            exchange_.resume(pending_.pair, pending_.id, pending_.channel, nowMs);
        } else {
            return "no row of colours to add";
        }
        return nullptr;
    }
    if (is("forget") || is("unlock")) {
        why_ = nullptr;
        exchange_.stop();
        if (is("forget") && (alone || damaged_)) return forget() ? nullptr : "the base station could not store it";
        if (!paired_) return "not paired";
        asked_ = is("forget") ? gate::kCmdUnpair : gate::kCmdUnlock;
        if (link_.command(asked_, nullptr, 0, nowMs, true)) return nullptr;
        asked_ = 0;
        return "too many commands waiting";
    }
    if (is("blink")) {
        char* end = nullptr;
        const uint32_t n = formText(form, "id", id, sizeof id) ? (uint32_t)strtoul(id, &end, 16) : 0;
        if (!end || *end || strlen(id) != 8) return "need id";
        // Either key would be lost to the new one, and with it that timer.
        if (paired_ && n != have_.id) return "this base station has a timer: forget that one first";
        if (pendingKept_ && n != pending_.id) return "another timer may have been added: add it again or give it up first";
        why_ = nullptr;
        exchange_.start(n, nowMs);
        return nullptr;
    }
    why_ = nullptr;
    exchange_.find(nowMs);
    return nullptr;
}

int Pairs::api(const char* method, const char* form, const char* against, uint32_t nowMs, char* out, size_t cap, size_t* len) {
    follow(nowMs);
    size_t n = 0;
    bool full = false;
    auto put = [&](const char* fmt, auto... args) {
        const int m = full ? -1 : snprintf(out + n, cap - n, fmt, args...);
        if (m < 0 || (size_t)m >= cap - n) full = true;
        else n += (size_t)m;
    };
    if (!strcmp(method, "POST")) {
        const char* why = act(form, against, nowMs);
        if (why) put("{\"ok\":false,\"error\":\"%s\"}", why);
        else put("%s", "{\"ok\":true}");
        *len = full ? 0 : n;
        return why ? 400 : 200;
    }
    static const char* const kSteps[] = {"idle", "finding", "exchanging", "row", "adding", "added", "failed"};
    const State s = exchange_.state();
    const char *step = kSteps[(unsigned)s], *why = why_;
    if (asked_) step = asked_ == gate::kCmdUnpair ? "forgetting" : "unlocking";
    else if (why) step = "failed";
    if (!why && s == State::Failed) {
        switch (exchange_.why()) {
        case pairing::Base::Why::Refused: why = text(exchange_.refusal()); break;
        case pairing::Base::Why::Silent: why = "the timer does not answer"; break;
        case pairing::Base::Why::Changed: why = "somebody else answered too"; break;
        case pairing::Base::Why::Late: why = "the time to compare the colours is over"; break;
        case pairing::Base::Why::None: break;
        }
    }
    if (!why && s == State::Adding) why = text(exchange_.refusal());   // why it takes its time
    put("{\"ok\":true,\"state\":\"%s\",\"id\":", damaged_ ? "damaged" : paired_ ? "paired" : "unpaired");
    if (paired_) put("\"%08lX\"", (unsigned long)have_.id);
    else put("%s", "null");
    put(",\"khz\":%lu,\"owner\":\"%s\",\"pending\":", (unsigned long)pairing::khz(paired_ ? have_.channel : 0), owner_);
    if (pendingKept_) put("\"%08lX\"", (unsigned long)pending_.id);
    else put("%s", "null");
    put(",\"unlocked_s\":%lu,\"step\":\"%s\",\"why\":",
        (unsigned long)(unlocked_ ? (pairing::kUnlockMs - (nowMs - unlockMs_) + 999) / 1000 : 0), step);
    if (why) put("\"%s\"", why);
    else put("%s", "null");
    put("%s", ",\"found\":[");
    for (unsigned i = 0; i < exchange_.found(); ++i) {
        const pairing::Found& f = exchange_.at(i);
        put("%s{\"id\":\"%08lX\",\"rssi\":%d,\"no\":", i ? "," : "", (unsigned long)f.id, (int)f.rssi);
        if (const char* no = text(f.no)) put("\"%s\"", no);
        else put("%s", "null");
        put(",\"paired\":%s,\"owner\":\"%s\"}", f.no == pairing::No::Paired ? "true" : "false", f.owner);
    }
    char row[pairing::kRowText] = "null";
    if (s == State::Row) pairing::text(exchange_.row(), row);
    put("],\"row\":%s,\"left_s\":%lu}", row, (unsigned long)((exchange_.rowLeftMs(nowMs) + 999) / 1000));
    *len = full ? 0 : n;
    return full ? 500 : 200;
}

}  // namespace base
