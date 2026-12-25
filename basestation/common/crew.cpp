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
    if (o.link) o.link->unpair(), pairs_.left(o.place);   // out of the ring
    o = Other();
}

bool Crew::change(unsigned place) {
    Pairs::Timer to, was;
    if (!wanted(place, &to)) return false;
    unsigned use = 0;
    while (use < Pairs::kTimers && !(pairs_.timer(use, &was) && was.use)) ++use;
    if (use == Pairs::kTimers || was.pair->net != use_.net()) return false;
    for (Other& o : others_) {
        if (!o.link || o.place != place || o.id != to.id || o.net != to.pair->net) continue;
        use_.change(*o.link);
        o.id = was.id, o.net = was.pair->net, o.place = use;
        return true;
    }
    return false;
}

// One more link does. A place that only changes its timer takes no more than before.
bool Crew::fits(uint32_t nowMs) {
    if (short_ && nowMs - shortMs_ < kMemoryMs) return false;
    short_ = freeBytes_ && freeBytes_() < sizeof(Link) + kLeaveBytes;
    shortMs_ = nowMs;
    return !short_;
}

void Crew::take(Other& o, unsigned place, const Pairs::Timer& t, bool wasOff, uint32_t nowMs) {
    o.link.reset(new (std::nothrow) Link);
    short_ = !o.link;
    if (short_) {
        shortMs_ = nowMs;
        return;
    }
    uint32_t run;
    random_((uint8_t*)&run, sizeof run);
    o.link->setRun(run);
    o.link->setModem(use_.modem());
    o.link->share(use_.ring());
    o.link->setModulation(modulation());
    o.link->hush(speed_ != Speed::Home);
    if (wasOff) o.link->likelyOff();
    o.link->pair(*t.pair, random_, t.id);
    o.id = t.id, o.net = t.pair->net, o.place = place, o.sinceMs = nowMs;
}

// Another timer held here is to have its place. Not before it was asked or
// while its answer may still come, nor with something for it to do.
bool Crew::givesPlace(const Other& o, uint32_t nowMs) const {
    const Link& l = *o.link;
    if (l.linkUp(nowMs) || l.awaiting() || !l.silent() || l.pendingCommands() || !l.due(nowMs)) return false;
    if (l.boot()) return l.silent() >= kBesideTries + kKeepPolls;
    return use_.linkUp(nowMs) || anyUp(nowMs) || nowMs - o.sinceMs >= kTryMs;
}

void Crew::follow(bool free, uint32_t nowMs) {
    Pairs::Timer t;
    if (free_ && !free) radioLeaves(nowMs);
    free_ = free;
    for (Other& o : others_)
        if (o.link && (!wanted(o.place, &t) || t.id != o.id || t.pair->net != o.net)) drop(o);
    unsigned waiting = 0;
    for (unsigned k = 0; k < Pairs::kTimers; ++k) waiting += wanted(k, &t) && !followed(k) && !sameNet(t.pair->net);
    unsigned left = waiting;
    if (!waiting) short_ = false;
    for (Other& o : others_) {
        if (!waiting) break;
        const bool wasOff = o.link.get();
        if (wasOff ? !givesPlace(o, nowMs) : !fits(nowMs)) continue;
        for (unsigned i = 0; i < Pairs::kTimers; ++i) {
            const unsigned k = (next_ + i) % Pairs::kTimers;
            if (!wanted(k, &t) || followed(k) || sameNet(t.pair->net)) continue;
            next_ = k + 1;
            left -= !wasOff;   // the one that leaves waits again
            drop(o);
            take(o, k, t, wasOff && (use_.linkUp(nowMs) || anyUp(nowMs)), nowMs);
            --waiting;
            break;
        }
    }

    // Those that are off share the time there is for them, those without a place too.
    unsigned off = 0;
    for (const Other& o : others_) off += o.link && !o.link->linkUp(nowMs);
    offMs_ = kBesideGapMs / (off + left ? off + left : 1);
    if (offMs_ < kOffMs) offMs_ = kOffMs;
    for (Other& o : others_)
        if (o.link) o.link->offEvery(offMs_ * (off ? off : 1));

    // What each has to know of the rest.
    const bool useUp = use_.linkUp(nowMs), useBusy = use_.busyItself(nowMs);
    unsigned up = 0, busy = 0;
    bool awaiting = false, flown = false;
    for (const Other& o : others_) {
        if (!o.link) continue;
        up += o.link->linkUp(nowMs);
        if (o.link->linkUp(nowMs) || o.link->guest().on) pairs_.heard(o.place, *o.link, nowMs);
        busy += o.link->busyItself(nowMs);
        awaiting |= o.link->awaiting(), flown |= o.link->flown(nowMs);
    }
    use_.beside(up, busy);
    for (Other& o : others_)
        if (o.link) o.link->beside(up + useUp > (o.link->linkUp(nowMs) ? 1u : 0u), busy + useBusy > (o.link->busyItself(nowMs) ? 1u : 0u));
    pace(awaiting || use_.awaiting(), nowMs);
    pairs_.beside(up, awaiting, flown, modulation() == air::kNear);
}

// Whether all that answer could be at the faster speed, or stay there.
Crew::Fit Crew::fit(uint32_t nowMs) {
    // The one in use may be looked for on everybody's channel, but not from there.
    if (!free_ || (speed_ == Speed::Near && !pairs_.home()) || !use_.ring().alone(nowMs)) return Fit::Not;
    const bool up = speed_ == Speed::Near || speed_ == Speed::Look;
    unsigned n = 0;
    bool busy = false, all = true, weak = false;
    each([&](Link& l) {
        float db;
        if (up ? !l.near() : !l.linkUp(nowMs)) {
            weak |= !up && l.heardWithin(nowMs, kWeakMs) && l.snr(&db) && db < kUpDb;
            return;
        }
        ++n;
        busy |= l.busyItself(nowMs);
        all &= l.goesNear() && !l.taking() && l.snr(&db);
        weak |= l.silent() >= kLostPolls || (l.snr(&db) && db < (up ? kDownDb : kUpDb));
    });
    return n < 2 || !busy || !all ? Fit::Not : weak ? Fit::Weak : Fit::Good;
}

void Crew::go(Speed s, uint32_t nowMs) {
    const bool was = modulation() == air::kNear;
    speed_ = s;
    ready_ &= was == (modulation() == air::kNear);
    speedMs_ = nowMs;
    use_.ring().near(modulation() == air::kNear);
    each([&](Link& l) { l.setModulation(modulation()); });
}

void Crew::goHome(bool failed, uint32_t nowMs) {
    const bool held = nearMs_ && nowMs - nearMs_ >= kHeldMs;
    waitMs_ = !failed || held || !waits_ ? kWaitMs : waitMs_ * 2 < kWaitMaxMs ? waitMs_ * 2 : kWaitMaxMs;
    waits_ = true;
    waitFromMs_ = steadyMs_ = nowMs;
    nearMs_ = lookMs_ = 0;
    go(Speed::Home, nowMs);
    each([](Link& l) { l.endNear(), l.hush(false); });
}

// As often as those that are off are asked at the usual speed.
uint32_t Crew::lookEvery() {
    if (!use_.near()) return kBesideUseMs;
    unsigned off = 0;
    each([&](Link& l) { off += !l.near(); });
    return off ? offMs_ : kLookEveryMs;
}

// At that speed still: tells those that answer to go back.
void Crew::leave(bool failed, uint32_t nowMs) {
    failed_ = failed;
    speed_ = Speed::Leaving;
    speedMs_ = nowMs;
    each([&](Link& l) { l.hush(!l.near() || l.silent() >= kLostPolls || !l.askNear(nowMs, 0, nowMs)); });
}

void Crew::pace(bool awaiting, uint32_t nowMs) {
    if (speed_ == Speed::Leaving) {
        unsigned left = 0, n = 0;
        each([&](Link& l) {
            if (l.near() && l.knowsNear()) l.hush(true);
            n += l.near(), left += l.near() && !l.hushed();
        });
        if (!free_ || !pairs_.home() || (!awaiting && (!left || nowMs - speedMs_ >= n * kLeaveEachMs))) goHome(failed_, nowMs);
        return;
    }
    const Fit f = fit(nowMs);
    if (speed_ == Speed::Home) {
        if (f != Fit::Good) steadyMs_ = nowMs;
        if (nowMs - steadyMs_ < kSteadyMs || (waits_ && nowMs - waitFromMs_ < waitMs_)) return;
        unsigned n = 0;
        each([&](Link& l) { n += l.linkUp(nowMs); });
        speed_ = Speed::Asked;
        speedMs_ = nowMs + n * kAskMs;
        bool all = true;
        each([&](Link& l) {
            l.hush(!l.linkUp(nowMs));   // it has its turn in the looks
            all &= l.hushed() || l.askNear(speedMs_, (uint16_t)(kHoldMs + n * kHoldEachMs), nowMs);
        });
        if (!all) goHome(true, nowMs);
        return;
    }
    if (f != Fit::Good) {
        if (speed_ == Speed::Near && free_ && pairs_.home()) return leave(f == Fit::Weak, nowMs);
        return goHome(f == Fit::Weak, nowMs);
    }
    switch (speed_) {
    case Speed::Home:
    case Speed::Leaving: break;
    case Speed::Asked: {
        if ((int32_t)(nowMs - speedMs_) < -(int32_t)kClearMs) break;
        each([](Link& l) { l.hush(true); });
        if (awaiting || (int32_t)(nowMs - speedMs_) < (int32_t)kSettleMs) break;
        bool all = true;
        each([&](Link& l) { all &= !l.near() || l.knowsNear(); });
        if (!all) return goHome(true, nowMs);
        nearMs_ = nowMs;
        longMs_ = nowMs - kLongEveryMs;
        go(Speed::Near, nowMs);
        each([](Link& l) { l.hush(!l.near()); });
        break;
    }
    case Speed::Near: {
        if (!ready_) break;
        if (use_.ring().lost() && (int32_t)(nowMs - longMs_) >= (int32_t)kLongEveryMs) lookMs_ = kLongMs, lookFromMs_ = longMs_ = nowMs + kLongAfterMs;
        if (!lookMs_ && nowMs - speedMs_ >= lookEvery()) lookMs_ = kLookMs, lookFromMs_ = nowMs;
        if (!lookMs_ || (int32_t)(nowMs - lookFromMs_) < 0) break;
        each([](Link& l) { l.hush(true); });
        if (awaiting) break;
        go(Speed::Look, nowMs);
        // There is time for one poll. A long look is for the sets on this
        // channel, and the one in use may be on everybody's.
        const Link* asked = nullptr;
        each([&](Link& l) {
            if (l.near() || !l.due(nowMs) || (&l == &use_ && lookMs_ == kLongMs)) return;
            if (!asked || l.sinceAsked(nowMs) > asked->sinceAsked(nowMs)) asked = &l;
        });
        each([&](Link& l) { l.hush(&l != asked); });
        break;
    }
    case Speed::Look: {
        bool more = false;
        each([&](Link& l) { more |= !l.near() && l.answers(); });
        if (more) return goHome(false, nowMs);   // it takes part, once it knows
        if (!ready_) break;
        if (nowMs - speedMs_ >= kLookPollMs) each([](Link& l) { l.hush(true); });
        if (awaiting || nowMs - speedMs_ < lookMs_) break;
        lookMs_ = 0;
        go(Speed::Near, nowMs);
        each([](Link& l) { l.hush(!l.near()); });
        break;
    }
    }
}

size_t Crew::poll(uint32_t nowMs, uint8_t* out, size_t cap) {
    if (!free_) return 0;
    // Away from their channel nothing is asked, but an answer that does not come is given up.
    for (Other& o : others_)
        if (o.link && (pairs_.home() || o.link->awaiting()))
            if (const size_t n = o.link->poll(nowMs, out, cap)) return n;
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

void Crew::radioLeaves(uint32_t nowMs) {
    for (Other& o : others_)
        if (o.link) o.link->radioLeaves();
    if (speed_ != Speed::Home) goHome(false, nowMs);
}

bool Crew::anyUp(uint32_t nowMs) const {
    for (const Other& o : others_)
        if (o.link && o.link->linkUp(nowMs)) return true;
    return false;
}

const char* Crew::raceHold(uint32_t nowMs) const {
    for (const Other& o : others_)
        if (o.link && o.link->linkUp(nowMs) && (o.link->raceHold() || o.link->roundOn())) return "a round is staged or runs on another timer: stop it first";
    return nullptr;
}

Link* Crew::of(uint32_t id) {
    if (!id) return nullptr;
    if (id == pairs_.inUse()) return &use_;
    for (Other& o : others_)
        if (o.link && o.id == id) return o.link.get();
    return nullptr;
}

uint32_t Crew::news(uint32_t nowMs) const {
    uint32_t h = 0;
    for (const Other& o : others_) h = (h * 31 + o.id) * 31 + (o.link ? o.link->news(nowMs) : 0);
    return h;
}

int Crew::api(char* out, size_t cap, size_t* len, uint32_t nowMs) const {
    TextOut j{out, cap};
    j.add("{\"ok\":true,\"max\":%u,\"near\":%s,\"snr_floor\":%.1f,\"timers\":[", kAtOnce, nearMs_ ? "true" : "false", (double)air::snrLimitDb((up() ? air::kNear : air::kModulation).sf));
    const char* sep = "";
    Pairs::Timer t;
    for (unsigned k = 0; k < Pairs::kTimers; ++k) {
        if (!pairs_.timer(k, &t)) continue;
        const Link* link = t.use ? &use_ : nullptr;
        for (const Other& o : others_)
            if (o.link && o.id == t.id) link = o.link.get();
        const char* why = link ? "null" : !pairs_.inUse() || t.channel == pairs_.channel() ? short_ ? "\"memory\"" : "\"room\"" : "\"channel\"";
        j.add("%s{\"id\":\"%08lX\",\"name\":\"%s\",\"use\":%s,\"why\":%s", sep, (unsigned long)t.id, t.name, t.use ? "true" : "false", why);
        sep = ",";
        const bool up = link && link->linkUp(nowMs);
        const char* not_ = t.guest ? "guest" : !up ? "link" : link->raceHold() || link->roundOn() ? "round" : nullptr;
        j.add(",\"mine\":%s,\"owner\":\"%s\",\"guest\":", t.mine ? "true" : "false", t.owner);
        if (t.guest) j.add("{\"by\":\"%s\",\"round\":%s,\"age_s\":%lu}", pairing::goodName(t.guest->by) ? t.guest->by : "", t.guest->round ? "true" : "false",
                           (unsigned long)((nowMs - t.guest->atMs) / 1000));
        else j.add("null");
        j.add(",\"start\":%s,\"start_why\":", not_ ? "false" : "true");
        if (not_) j.add("\"%s\"", not_);
        else j.add("null");
        j.add(",\"start_wait_s\":null,\"board\":null");   // no wait is known here, and no timer says its board yet
        if (link) {
            uint32_t ms;
            j.add(",\"up\":%s,\"boot\":%u,\"run\":%lu,\"next\":%lu,\"sent_to\":", up ? "true" : "false", link->boot(), (unsigned long)link->passRun(),
                (unsigned long)link->passCount() + 1);
            if (link->sentUpTo(&ms)) j.add("%lu", (unsigned long)ms);
            else j.add("null");
            j.add(",\"race\":%u,", link->race());
            j.wrote(link->brief(nowMs, j.at(), j.room()));
        }
        j.add("}");
    }
    j.add("]");
    pairs_.around(j, nowMs);
    j.add("}");
    *len = j.length();
    return j.full ? 500 : 200;
}

}  // namespace base
