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
    case pairing::No::Paired: return "it is paired already: open it on its own page";
    case pairing::No::Round: return "a round is on";
    case pairing::No::Trial: return "it is being updated";
    case pairing::No::Storage: return "it could not store the pair";
    case pairing::No::Battery: return "it needs a cable, or its lights have no power";
    }
    return "it says no";
}

}  // namespace

void Pairs::hold(const pairing::Record& r) {
    have_ = r;
    paired_ = true;
    damaged_ = common_ = expected_ = false;
    link_.pair(have_.pair, random_);
}

void Pairs::begin(const uint8_t* pair, size_t n, const uint8_t* pending, size_t m, uint32_t nowMs) {
    pairing::Record r;
    if (n && pairing::read(pair, n, r)) hold(r);
    else damaged_ = n;
    // One that cannot be read is as good as none: the timer may hold it all
    // the same, and is then opened on its own page.
    if (m && pairing::read(pending, m, pending_)) {
        adding_ = true;
        exchange_.add(pending_.pair, pending_.id, pending_.channel, nowMs);
    }
    crypto_wipe(&r, sizeof r);
}

bool Pairs::active() const {
    const State s = exchange_.state();
    return s == State::Finding || s == State::Exchanging || s == State::Row || s == State::Adding;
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
        adding_ = false;
    }
    if (forgetting_ && !link_.waits(gate::kCmdUnpair)) {
        forgetting_ = false;
        if (link_.failed(gate::kCmdUnpair)) why_ = "the timer did not answer: it may still hold the pair";
        else if (!forget()) why_ = "the base station could not forget the pair";
    }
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
    pending_.pair = exchange_.pair();
    pending_.id = exchange_.id();
    pending_.channel = best;
    wanted_ = false;
    uint8_t record[pairing::kRecordBytes];
    pairing::write(pending_, record);
    if (keep_.save(Slot::Pending, record, sizeof record)) {
        adding_ = true;
        exchange_.add(pending_.pair, pending_.id, pending_.channel, nowMs);
    } else {
        why_ = "the base station could not store the pair";
        exchange_.stop();
    }
    crypto_wipe(record, sizeof record);
}

bool Pairs::forget() {
    if (!keep_.save(Slot::Pair, nullptr, 0)) return false;
    link_.unpair();
    crypto_wipe(&have_, sizeof have_);
    paired_ = damaged_ = common_ = expected_ = false;
    return true;
}

uint32_t Pairs::khz(bool fast, bool away, bool moving, uint32_t nowMs) {
    follow(nowMs);
    link_.seeking(paired_ && moving);
    if (active()) {
        if (exchange_.state() == State::Row && listenOn_ < pairing::kChannels) return khz_ = pairing::khz(listenOn_);
        return khz_ = pairing::khz(exchange_.onNewChannel(nowMs) ? pending_.channel : 0);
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
    formText(form, "do", what, sizeof what);
    if (!strcmp(what, "cancel")) {
        if (adding_ && !keep_.save(Slot::Pending, nullptr, 0)) return "the base station could not store it";
        exchange_.stop();
        crypto_wipe(&pending_, sizeof pending_);
        adding_ = false;
        why_ = nullptr;
        return nullptr;
    }
    const bool forgets = !strcmp(what, "forget"), finds = !strcmp(what, "find"), blinks = !strcmp(what, "blink");
    if (!strcmp(what, "add")) {
        // What was asked before still holds: the row is on the page.
        if (exchange_.state() != State::Row) return "no row of colours to add";
        if (hold) return hold;
        wanted_ = true;
        return nullptr;
    }
    if (!forgets && !finds && !blinks) return "need do=find, blink, add, cancel or forget";
    if (hold) return hold;
    if (adding_) return "a timer is still being added";
    if (forgetting_) return "the pair is being forgotten";
    if (forgets) {
        long alone = 0;
        formInt(form, "alone", &alone);
        why_ = nullptr;
        exchange_.stop();
        if (alone || damaged_) return forget() ? nullptr : "the base station could not store it";
        if (!paired_) return "not paired";
        if (!link_.command(gate::kCmdUnpair, nullptr, 0, nowMs, true)) return "too many commands waiting";
        forgetting_ = true;
        return nullptr;
    }
    if (blinks) {
        char* end = nullptr;
        const unsigned long n = formText(form, "id", id, sizeof id) ? strtoul(id, &end, 16) : 0;
        if (!end || *end || strlen(id) != 8) return "need id";
        why_ = nullptr;
        exchange_.start((uint32_t)n, nowMs);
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
    if (forgetting_) step = "forgetting";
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
    put(",\"khz\":%lu,\"step\":\"%s\",\"why\":", (unsigned long)pairing::khz(paired_ ? have_.channel : 0), step);
    if (why) put("\"%s\"", why);
    else put("%s", "null");
    put("%s", ",\"found\":[");
    for (unsigned i = 0; i < exchange_.found(); ++i) {
        const pairing::Found& f = exchange_.at(i);
        put("%s{\"id\":\"%08lX\",\"rssi\":%d,\"no\":", i ? "," : "", (unsigned long)f.id, (int)f.rssi);
        if (const char* no = text(f.no)) put("\"%s\"}", no);
        else put("%s", "null}");
    }
    char row[pairing::kRowText] = "null";
    if (s == State::Row) pairing::text(exchange_.row(), row);
    put("],\"row\":%s,\"left_s\":%lu}", row, (unsigned long)((exchange_.rowLeftMs(nowMs) + 999) / 1000));
    *len = full ? 0 : n;
    return full ? 500 : 200;
}

}  // namespace base
