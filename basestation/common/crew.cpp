#include "crew.h"

#include <stdio.h>

#include <new>

namespace base {

// Held here, on the channel of the one in use, and not that one.
bool Crew::wanted(unsigned place, Pairs::Timer* t) const {
    return pairs_.inUse() && pairs_.timer(place, t) && !t->use && t->channel == pairs_.channel();
}

bool Crew::followed(unsigned place) const {
    for (const Other& o : others_)
        if (o.link && o.place == place) return true;
    return false;
}

// A packet on the air names the net only: two alike could not be told apart.
bool Crew::sameNet(uint16_t net) const {
    for (const Other& o : others_)
        if (o.link && o.net == net) return true;
    Pairs::Timer t;
    for (unsigned k = 0; k < Pairs::kTimers; ++k)
        if (pairs_.timer(k, &t) && t.use && t.pair->net == net) return true;
    return false;
}

void Crew::drop(Other& o) {
    if (o.link) o.link->unpair();   // out of the ring
    if (polled_ == &o) polled_ = nullptr;
    o = Other();
}

void Crew::take(Other& o, unsigned place, const Pairs::Timer& t, uint32_t nowMs) {
    o.link.reset(new (std::nothrow) Link);
    if (!o.link) return;
    uint32_t run;
    random_((uint8_t*)&run, sizeof run);
    o.link->setRun(run);
    o.link->setModem(use_.modem());
    o.link->share(use_.ring());
    o.link->pair(*t.pair, random_);
    o.id = t.id, o.net = t.pair->net, o.place = place, o.sinceMs = nowMs;
}

void Crew::follow(bool free, uint32_t nowMs) {
    Pairs::Timer t;
    if (free_ && !free) radioLeaves();
    free_ = free;
    for (Other& o : others_)
        if (o.link && (!wanted(o.place, &t) || t.id != o.id || t.pair->net != o.net)) drop(o);
    unsigned waiting = 0;
    for (unsigned k = 0; k < Pairs::kTimers; ++k) waiting += wanted(k, &t) && !followed(k) && !sameNet(t.pair->net);
    noRoom_ = waiting;
    for (Other& o : others_) {
        if (!waiting) break;
        // Not while its answer may still come, nor with something for it to do.
        if (o.link && (nowMs - o.sinceMs < kTryMs || o.link->linkUp(nowMs) || o.link->awaiting() || o.link->pendingCommands())) continue;
        for (unsigned i = 0; i < Pairs::kTimers; ++i) {
            const unsigned k = (next_ + i) % Pairs::kTimers;
            if (!wanted(k, &t) || followed(k) || sameNet(t.pair->net)) continue;
            next_ = k + 1;
            drop(o);
            take(o, k, t, nowMs);
            --waiting;
            break;
        }
    }

    // What each has to know of the rest.
    const bool useUp = use_.linkUp(nowMs), useBusy = use_.busyItself(nowMs);
    unsigned up = 0, busy = 0;
    bool awaiting = false;
    for (const Other& o : others_) {
        if (!o.link) continue;
        up += o.link->linkUp(nowMs), busy += o.link->busyItself(nowMs);
        awaiting |= o.link->awaiting();
    }
    use_.beside(up, busy);
    pairs_.beside(up, awaiting);
    for (Other& o : others_)
        if (o.link) o.link->beside(up + useUp > (o.link->linkUp(nowMs) ? 1u : 0u), busy + useBusy > (o.link->busyItself(nowMs) ? 1u : 0u));
}

size_t Crew::poll(uint32_t nowMs, uint8_t* out, size_t cap) {
    if (!free_ || !pairs_.home()) return 0;
    for (Other& o : others_)
        if (o.link)
            if (const size_t n = o.link->poll(nowMs, out, cap)) return polled_ = &o, n;
    return 0;
}

bool Crew::received(const uint8_t* data, size_t n, int rssi, float snr, uint32_t nowMs) {
    const uint16_t net = gate::netOnAir(data, n);
    if (!net) return false;
    for (Other& o : others_) {
        if (!o.link || o.net != net) continue;
        o.link->received(data, n, rssi, snr, nowMs);
        return true;
    }
    return false;
}

void Crew::radioLeaves() {
    for (Other& o : others_)
        if (o.link) o.link->radioLeaves();
}

bool Crew::anyUp(uint32_t nowMs) const {
    for (const Other& o : others_)
        if (o.link && o.link->linkUp(nowMs)) return true;
    return false;
}

Link* Crew::of(uint32_t id) {
    if (!id) return nullptr;
    if (id == pairs_.inUse()) return &use_;
    for (Other& o : others_)
        if (o.link && o.id == id) return o.link.get();
    return nullptr;
}

int Crew::api(char* out, size_t cap, size_t* len, uint32_t nowMs) const {
    size_t n = 0;
    bool full = false;
    auto add = [&](const char* fmt, auto... v) {
        const int k = snprintf(out + n, cap - n, fmt, v...);
        if (k < 0 || n + (size_t)k >= cap) full = true;
        else n += (size_t)k;
    };
    add("{\"ok\":true,\"max\":%u,\"timers\":[", kAtOnce);
    const char* sep = "";
    Pairs::Timer t;
    for (unsigned k = 0; k < Pairs::kTimers; ++k) {
        if (!pairs_.timer(k, &t)) continue;
        const Link* link = t.use ? &use_ : nullptr;
        for (const Other& o : others_)
            if (o.link && o.id == t.id) link = o.link.get();
        const char* why = link ? "null" : !pairs_.inUse() || t.channel == pairs_.channel() ? "\"room\"" : "\"channel\"";
        add("%s{\"id\":\"%08lX\",\"name\":\"%s\",\"use\":%s,\"why\":%s", sep, (unsigned long)t.id, t.name, t.use ? "true" : "false", why);
        sep = ",";
        if (link) {
            const bool up = link->linkUp(nowMs);
            uint32_t ms;
            add(",\"up\":%s,\"boot\":%u,\"run\":%lu,\"next\":%lu,\"sent_to\":", up ? "true" : "false", link->boot(), (unsigned long)link->passRun(),
                (unsigned long)link->passCount() + 1);
            if (link->sentUpTo(&ms)) add("%lu", (unsigned long)ms);
            else add("%s", "null");
            add(",\"race\":%u", link->race());
        }
        add("%s", "}");
    }
    add("%s", "]}");
    *len = n;
    return full ? 500 : 200;
}

}  // namespace base
