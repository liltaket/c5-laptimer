#include "pairs.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <initializer_list>

#include "../../firmware/src/keeper.h"
#include "../../firmware/src/text_out.h"
#include "../../firmware/src/third_party/monocypher/monocypher.h"

namespace base {
namespace {

// In what is stored. Older firmware kept others' timers there too, lent to it:
// those are let go of, as nothing of a friend's is stored any more.
constexpr uint8_t kBorrowed = 1;
constexpr unsigned kToShift = 2;   // above it, and one that had a meaning then: Held::to
static_assert(pairing::kChannels <= 4, "two bits");
constexpr char kNotStored[] = "the base station could not store it", kNotHeld[] = "not paired with it",
               kNameRule[] = "need name: 24 bytes at most, without quotes or &",
               kFull[] = "it holds eight timers, the most it can: forget one first",
               kMaybeAdded[] = "a timer may have been added: add it again or give it up first",
               kTooOld[] = "its firmware is too old to be used by others: its owner has to update it";

static_assert(gate::kLentName == pairing::kOwnerBytes);

const char* text(pairing::No no) {
    switch (no) {
    case pairing::No::None: return nullptr;
    case pairing::No::Paired: return "its owner has it";
    case pairing::No::Round: return "a round is on";
    case pairing::No::Trial: return "it is being updated";
    case pairing::No::Storage: return "it could not store the pair";
    case pairing::No::Dark: return "its lights have no power: plug it in";
    case pairing::No::Busy: return "another base station is adding it";
    case pairing::No::Soon: return "it was just tried: again in a minute or two";
    case pairing::No::Own: return "its owner lets nobody else use it";
    }
    return "it says no";
}

// Eight digits, or false.
bool idFrom(const char* form, uint32_t* id) {
    char digits[9] = "", *end = nullptr;
    if (!formText(form, "id", digits, sizeof digits) || strlen(digits) != 8) return false;
    *id = (uint32_t)strtoul(digits, &end, 16);
    return !*end;
}

}  // namespace

void Pairs::Held::clear() {
    crypto_wipe(&record, sizeof record);
    *this = Held();
}

unsigned Pairs::damaged() const {
    unsigned n = 0;
    for (unsigned k = 0; k < kTimers; ++k) n += held_[k].is == Held::Is::Damaged;
    return n;
}

bool Pairs::timer(unsigned place, Timer* t) const {
    if (place >= kTimers || held_[place].is != Held::Is::Good) return false;
    const Held& h = held_[place];
    *t = {h.record.id, h.name, &h.record.pair, h.record.channel, place == use_, h.mine, h.owner, h.mine && h.guest.on ? &h.guest : nullptr, h.take != Link::Take::No, h.mine ? -1 : h.ownerSeats};
    return true;
}

int Pairs::pairedIds(uint32_t (&id)[kMost]) {
    static_assert(kPlaces == kMost);
    int n = 0;
    for (const Held& h : held_) {
        if (h.is == Held::Is::Damaged) return -1;
        if (h.is == Held::Is::Good) id[n++] = h.record.id;
    }
    return n;
}

unsigned Pairs::placeOf(uint32_t id) const {
    unsigned k = 0;
    while (k < kTimers && (held_[k].is != Held::Is::Good || held_[k].record.id != id)) ++k;
    return k;
}

unsigned Pairs::placeIn(const char* form) const {
    uint32_t id;
    if (strncmp(form, "id=", 3) && !strstr(form, "&id=")) return use_;
    return idFrom(form, &id) ? placeOf(id) : kTimers;
}

unsigned Pairs::emptyPlace() const {
    unsigned k = 0;
    while (k < kTimers && held_[k].is != Held::Is::Empty) ++k;
    return k;
}

const pairing::Found* Pairs::foundOf(uint32_t id) const {
    for (unsigned i = 0; i < exchange_.found(); ++i)
        if (exchange_.at(i).id == id) return &exchange_.at(i);
    return nullptr;
}

bool Pairs::save(unsigned place, const Held& h) {
    if (!h.mine) return true;
    uint8_t stored[kStored] = {}, record[pairing::kRecordBytes];
    pairing::write(h.record, record);
    memcpy(stored, record, sizeof record);
    stored[sizeof record] = h.to << kToShift;
    memcpy(stored + sizeof record + 1 + pairing::kOwnerBytes, h.name, strlen(h.name));
    const bool ok = keep_.save(place, stored, sizeof stored);
    crypto_wipe(record, sizeof record);
    crypto_wipe(stored, sizeof stored);
    return ok;
}

// From now on the link is this one's. One that is followed already keeps the
// session it has and all its passes, and so does the one before.
void Pairs::use(unsigned place) {
    const bool followed = others_ && paired() && place < kTimers && place != use_ && others_->change(place);
    if (!followed)
        for (const unsigned k : {use_, place})
            if (k < kTimers) left(k);
    if (place != aside_) linked_ = false;   // not known yet
    // Where it goes back to when a friend's timer is gone. Not while another one has the link only to be forgotten.
    if (place < kTimers && back_ == kTimers) {
        const Held* was = paired() ? &held_[use_] : aside_ < kTimers ? &held_[aside_] : nullptr;
        if (held_[place].mine) before_ = 0;
        else if (was && was->is == Held::Is::Good && was->mine) before_ = was->record.id;
    }
    use_ = place;
    aside_ = kTimers;
    stopping_ = telling_ = false;
    lostLooks_ = 0;
    on_ = expected_ = On::Own;
    looked_ = On::Common;
    pauseMs_ = 0;
    newly_ = true;
    if (followed) lookedFrom_ = link_.silent();   // on its own channel so far
    else if (paired()) link_.pair(held_[place].record.pair, random_, held_[place].record.id);
    else link_.unpair();
}

void Pairs::updating(bool active, bool done, uint32_t nowMs) {
    updates_ = active;
    if (aside_ == kTimers) return;
    if (active) updated_ = true;
    if (active || this->active() || adding_ || link_.raceHold(nowMs)) asideMs_ = nowMs;
    else if ((updated_ && done) || nowMs - asideMs_ >= kAsideMs) use(aside_);
}

void Pairs::begin(uint32_t nowMs) {
    keep_.loadOwner(owner_);
    if (!pairing::goodName(owner_)) owner_[0] = 0;
    onlyOwn_ = keep_.loadOnlyOwn();
    for (unsigned k = 0; k < kPlaces; ++k) {
        Held& h = held_[k];
        uint8_t stored[kStored] = {};
        const size_t n = keep_.load(k, stored);
        if (n) h.is = n == kStored && pairing::read(stored, pairing::kRecordBytes, h.record) ? Held::Is::Good : Held::Is::Damaged;
        if (h.is == Held::Is::Good) {
            const uint8_t* at = stored + pairing::kRecordBytes;
            const bool lent = *at & kBorrowed;
            h.to = *at >> kToShift & 3;
            memcpy(h.name, at + 1 + pairing::kOwnerBytes, pairing::kOwnerBytes);
            if (!pairing::goodName(h.name)) h.name[0] = 0;
            if (lent) h.clear(), keep_.save(k, nullptr, 0);   // not taken: the next start tries again
        }
        crypto_wipe(stored, sizeof stored);
    }
    // One added, whose pair was stored and this one not removed.
    const unsigned done = pending().is == Held::Is::Good ? placeOf(pending().record.id) : kTimers;
    if (done < kTimers && held_[done].record.pair.net == pending().record.pair.net &&
        !crypto_verify32(held_[done].record.pair.key, pending().record.pair.key)) {
        keep_.save(kPending, nullptr, 0);
        pending().clear();
    }
    // One that cannot be read is not passed over for another: that is for
    // whoever sees it to decide.
    unsigned k = keep_.loadUse();
    if (k >= kTimers || held_[k].is == Held::Is::Empty)
        for (k = 0; k < kTimers && held_[k].is != Held::Is::Good;) ++k;
    if (k < kTimers && held_[k].is == Held::Is::Good) use(k);
    // Not by itself with another in use, which would wait for it.
    if (pending().is == Held::Is::Good && !paired()) {
        adding_ = true;
        addMs_ = nowMs;
        stepId_ = pending().record.id;
        exchange_.resume(pending().record.pair, pending().record.id, pending().record.channel, nowMs);
    } else if (pending().is == Held::Is::Damaged) {
        why_ = "a timer was being added, but its pair cannot be read: add it again";
    }
}

bool Pairs::busy() const {
    const State s = exchange_.state();
    return s == State::Finding || s == State::Exchanging || s == State::Row || s == State::Adding || exchange_.leaving();
}

size_t Pairs::poll(uint32_t nowMs, uint8_t* out, size_t cap) {
    follow(nowMs);
    return busy() ? exchange_.poll(nowMs, out, cap) : around_.poll(nowMs, out, cap);
}

bool Pairs::received(const uint8_t* data, size_t n, int rssi, uint32_t nowMs) {
    if (!active()) return false;
    if (exchange_.state() == State::Row) {
        if (listenOn_ && listenOn_ < pairing::kChannels && n && data[0] == lorapkt::kMagic) ++heard_[listenOn_];
        return true;
    }
    pairing::Base& at = busy() ? exchange_ : around_;
    lorapkt::Packet p;
    if (n < lorapkt::kHeader || data[0] != lorapkt::kMagic) return true;
    if (data[2] < lorapkt::kTypePairFind || data[2] > lorapkt::kTypePairCancel) at.overheard(nowMs);
    if (lorapkt::decode(data, n, p)) at.received(p, (float)rssi, nowMs);
    return true;
}

void Pairs::followLinked(uint32_t nowMs) {
    if (active() || adding_ || aside_ < kTimers) awayMs_ = nowMs;
    else if (link_.linkUp(nowMs)) linked_ = true;
    else if (nowMs - awayMs_ >= kBackMs) linked_ = false;
}

void Pairs::follow(uint32_t nowMs) {
    followLinked(nowMs);
    if (joining_ && exchange_.state() == State::Row) {
        join(nowMs);
    } else if (exchange_.state() == State::Row) {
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
        unsigned k = placeOf(pending().record.id);
        if (k == kTimers) k = emptyPlace();
        adding_ = false;
        // Until its key is stored in its place it stays pending: nobody else has it.
        if (k == kTimers) {
            why_ = "it holds eight timers, the most it can: forget one, then add it again";
        } else if (!save(k, pending())) {
            why_ = "the base station could not store the pair: add it again";
        } else {
            // One that counts the laps, or only waits for this, goes on with
            // it. The new one is followed beside it.
            const bool mine = pending().mine;
            const unsigned was = paired() ? use_ : aside_;
            const bool stays = mine && was < kTimers && was != k && linked_;
            if (mine) keep_.save(kPending, nullptr, 0);   // still there after a restart: begin() sees that it is done
            if (mine && !stays && !keep_.saveUse((uint8_t)k)) why_ = "the timer is added, but the base station could not store that it is the one in use: choose it again";
            held_[k].clear();
            held_[k] = pending();
            held_[k].heard = true, held_[k].heardMs = nowMs, held_[k].on = joinOn_;
            answeredMs_ = nowMs;   // it is called now: no look around on other channels
            pending().clear();
            if (joining_) joining_ = false, exchange_.stop(), gone_.id = 0;   // the next loss is another one
            if (!stays) use(k);
            else if (!paired()) use(was);
        }
    }
    if (adding_ && nowMs - addMs_ >= kAddForMs) {
        adding_ = false;
        why_ = exchange_.refusal() != pairing::No::None ? text(exchange_.refusal()) : "the timer did not confirm it";
        exchange_.stop();
        if (joining_) pending().clear();
    }
    if (!adding_ && !busy()) joining_ = false;
    if (paired()) followRole(use_, link_, nowMs);
    if (paired()) followMove(nowMs);
    followForgetting(nowMs);
    followStopping(nowMs);
    followFriends(nowMs);
    if (paired()) tellOwner(held_[use_], link_, nowMs), tellOnlyOwn(held_[use_], link_, nowMs);
    lookAround(nowMs);
}

void Pairs::heard(unsigned place, Link& link, uint32_t nowMs) {
    Held& h = held_[place];
    if (link.linkUp(nowMs)) h.heard = h.met = true, h.heardMs = nowMs;
    if (followRole(place, link, nowMs)) tellOwner(h, link, nowMs), tellOnlyOwn(h, link, nowMs);
}

// What the timer says of whose it is, and of who has it now. False: it is not held any more.
bool Pairs::followRole(unsigned place, Link& link, uint32_t nowMs) {
    Held& h = held_[place];
    const Link::Guest& g = link.guest();
    if (!h.mine && g.on) {
        gone(place, g.other ? "other" : "taken", g.by, nowMs);
        return false;
    }
    if (!h.mine) h.ownerSeats = link.ownerSeats();
    if (h.mine) {
        if (g.on && (!h.guest.on || g.round)) h.idleMs = g.atMs;
        h.guest = g.on ? g : link.boot() ? Link::Guest() : h.guest;
        const bool older = g.on && !g.stays && !g.round && nowMs - h.idleMs >= kOlderMs && nowMs - g.atMs < kStopMs;
        if (!g.on && link.linkUp(nowMs)) h.take = Link::Take::No;
        const Link::Take how = h.take != Link::Take::No ? h.take : older ? Link::Take::Now : g.on && onlyOwn_ ? Link::Take::AfterRound : Link::Take::No;
        if (link.taking() != how) link.takeBack(how);
        if (!g.on && link.roleKnown() && link.canOnlyOwn()) h.onlyOwn = link.onlyOwn();
    }
    if (!h.mine || !link.roleKnown() || !link.visits()) return true;
    // It has another owner than this one thought.
    h.mine = false;
    h.heardMs = nowMs;
    if (!keep_.save(place, nullptr, 0)) why_ = kNotStored;
    return true;
}

// Somebody else has it, and this one is its guest no more.
void Pairs::gone(unsigned place, const char* why, const char* owner, uint32_t nowMs) {
    const Held& h = held_[place];
    const bool asked = forgetting_ && place == use_;
    if (!asked) {
        gone_.id = h.record.id, gone_.atMs = nowMs, gone_.why = why;
        snprintf(gone_.owner, sizeof gone_.owner, "%s", *owner && pairing::goodName(owner) ? owner : h.owner);
    }
    drop(place);
    if (asked) endForgetting(nullptr);
}

// One that is silent for so long has let go of its guest as well.
void Pairs::followFriends(uint32_t nowMs) {
    for (unsigned k = 0; k < kTimers; ++k) {
        const Held& h = held_[k];
        if (h.is == Held::Is::Good && !h.mine && nowMs - h.heardMs >= pairing::kGuestGoneMs && !(forgetting_ && k == use_)) gone(k, "silent", "", nowMs);
    }
    if (exchange_.state() == State::Finding && noted_ != exchange_.found())   // a new one may be anywhere among them: the loudest is first
        for (noted_ = 0; noted_ < exchange_.found(); ++noted_) note(exchange_.at(noted_), nowMs);
}

bool Pairs::Near::alone() const {
    return is.guests && is.no == pairing::No::None;
}

const Pairs::Near* Pairs::nearOf(uint32_t id, uint32_t nowMs) const {
    for (const Near& n : near_)
        if (n.id == id && nowMs - n.atMs < kNearMs) return &n;
    return nullptr;
}

void Pairs::note(const pairing::Found& f, uint32_t nowMs) {
    const unsigned k = placeOf(f.id);
    if (!f.owned || (k < kTimers && held_[k].mine)) return;
    Near* to = near_;   // its own place, else an empty one or the oldest
    for (Near& n : near_) {
        if (n.id == f.id) {
            to = &n;
            break;
        }
        if (to->id && (!n.id || nowMs - n.atMs > nowMs - to->atMs)) to = &n;
    }
    to->id = f.id, to->atMs = nowMs, to->is = f;
}

unsigned Pairs::lostFriend(uint32_t nowMs) const {
    unsigned k = 0;
    while (k < kTimers && (held_[k].is != Held::Is::Good || held_[k].mine || nowMs - held_[k].heardMs < kFriendLostMs)) ++k;
    return k;
}

// While somebody wants to know, and no timer held here answers: one channel at
// a time, so that one that comes on is not kept waiting. For a friend's that
// has fallen silent also beside one that answers, and every second time where
// it was found: without a guest it is there, and one question may be lost.
void Pairs::lookAround(uint32_t nowMs) {
    const Link::Guest& g = link_.guest();
    if (link_.linkUp(nowMs) || besideUp_ || (g.on && nowMs - g.atMs < kLookAfterMs + kGuestGapMs)) answeredMs_ = nowMs;
    const bool may = !busy() && !adding_ && !forgetting_ && !stopping_ && !updates_ && !away_ && aside_ == kTimers && !closed() && link_.taking() == Link::Take::No;
    if (looks_ && may && around_.state() == State::Finding) return;
    if (looks_) {
        looks_ = false;
        const bool whole = around_.state() == State::Idle;
        if (!whole) around_.stop();
        for (unsigned i = 0; whole && i < around_.found(); ++i) {
            const pairing::Found& f = around_.at(i);
            note(f, nowMs);
            const unsigned k = placeOf(f.id);
            if (k == kTimers || held_[k].mine || nowMs - held_[k].heardMs < kLookAfterMs) continue;
            // A friend's that does not answer this one, and is near.
            // One that never got through to its guest went back by itself.
            const bool unmet = !held_[k].met && nowMs - held_[k].heardMs >= pairing::kMeetMs;
            if (!f.use.guest) gone(k, unmet ? "silent" : f.use.hadGuest || !f.guests ? "taken" : "restart", f.owner, nowMs);
            else if (f.use.net != held_[k].record.pair.net) gone(k, "other", f.owner, nowMs);
            else held_[k].heardMs = nowMs;   // this one is its guest still: it has not asked, or is not heard
        }
        return;
    }
    const unsigned lost = lostFriend(nowMs);
    if (lost == kTimers) lostLooks_ = 0;
    const bool wanted = !onlyOwn_ && wants_ && nowMs - wantedMs_ < kWantedMs && nowMs - answeredMs_ >= kLookAfterMs;
    if (!may || (!wanted && lost == kTimers) || link_.raceHold(nowMs) || (others_ && others_->raceHold(nowMs))) return;
    if (aroundMs_ && nowMs - aroundMs_ < (wanted || lostLooks_ < kLostFriendLooks ? kLookEveryMs : kWantedMs)) return;
    const uint8_t was = lost < kTimers && lostLooks_++ % 2 == 0 ? held_[lost].on : 0;
    looks_ = true;
    aroundMs_ = nowMs;
    around_.find(nowMs, was ? was : lookOn_ = (uint8_t)(1 + lookOn_ % (pairing::kChannels - 1)));
}

void Pairs::around(TextOut& j, uint32_t nowMs) {
    wants_ = true, wantedMs_ = nowMs;
    j.add(",\"others\":[");
    const char* sep = "";
    for (const Near& n : near_) {
        if (onlyOwn_ || !n.id || nowMs - n.atMs >= kNearMs || placeOf(n.id) < kTimers) continue;
        const bool alone = n.alone();
        const char* why = n.is.no == pairing::No::Trial ? "update" : n.is.no == pairing::No::Own || n.is.no == pairing::No::Paired ? "own" : "round";
        if (!n.is.guests) why = "old";
        const uint32_t age = (nowMs - n.atMs) / 1000;
        j.add("%s{\"id\":\"%08lX\",\"owner\":\"%s\",\"alone\":%s,\"why\":", sep, (unsigned long)n.id, n.is.owner, alone ? "true" : "false");
        if (alone) j.add("null");
        else j.add("\"%s\"", why);
        j.add(",\"guest\":%s,\"flew_s\":", n.is.use.guest ? "true" : "false");
        if (n.is.use.flewS != pairing::kNotFlown) j.add("%lu", (unsigned long)(n.is.use.flewS + age));
        else j.add("null");
        j.add(",\"rssi\":%d,\"age_s\":%lu}", (int)n.is.rssi, (unsigned long)age);
        sep = ",";
    }
    j.add("],\"back\":");
    if (gone_.id && nowMs - gone_.atMs < kToldMs) j.add("{\"id\":\"%08lX\",\"owner\":\"%s\",\"why\":\"%s\"}", (unsigned long)gone_.id, gone_.owner, gone_.why);
    else j.add("null");
}

void Pairs::guestOf(TextOut& j, const Timer& t, uint32_t nowMs) {
    j.add("\"guest\":");
    if (const Link::Guest* g = t.guest) {
        j.add("{\"by\":\"%s\",\"round\":%s,\"age_s\":%lu,\"back\":%s,\"off\":", pairing::goodName(g->by) ? g->by : "", g->round ? "true" : "false",
            (unsigned long)((nowMs - g->atMs) / 1000), t.back ? "true" : "false");
        for (unsigned i = 0; i < g->offs; ++i) j.add("%c%u", i ? ',' : '[', g->off[i]);
        j.add(!g->offKnown ? "null}" : g->offs ? "]}" : "[]}");
    } else {
        j.add("null");
    }
    if (t.ownerSeats >= 0) j.add(",\"owner_seats\":%d", t.ownerSeats);
    else j.add(",\"owner_seats\":null");
}

// The timer in use is told once it answers.
void Pairs::followForgetting(uint32_t nowMs) {
    if (!forgetting_) return;
    bool silent = false;
    if (!asked_) {
        if (link_.guest().on) return endForgetting(Link::kGuestThere);
        if (link_.linkUp(nowMs)) asked_ = link_.command(gate::kCmdUnpair, nullptr, 0, nowMs, true);
        else silent = nowMs - forgetMs_ >= kForgetMs;
        if (!silent) return;
    } else if (link_.waits(gate::kCmdUnpair)) {
        return;
    } else {
        silent = link_.failed(gate::kCmdUnpair);
    }
    // A friend's forgets its guest by itself.
    if (silent && held_[use_].mine) endForgetting("the timer did not answer: it may still hold the pair");
    else endForgetting(drop(use_) ? nullptr : "the base station could not forget the pair");
}

void Pairs::endForgetting(const char* why) {
    forgetting_ = asked_ = false;
    if (why) why_ = why;
    if (back_ < kTimers && back_ != use_) use(back_);
    back_ = kTimers;
}

void Pairs::followStopping(uint32_t nowMs) {
    if (!stopping_) return;
    Held& h = held_[use_];
    if (h.take == Link::Take::No) {
        stopping_ = false;
    } else if (h.take == Link::Take::AfterRound && h.guest.on && h.guest.round) {
        stopping_ = false;   // a round after all: it is back when that is over
    } else if (nowMs - stopMs_ >= kStopMs) {
        stopping_ = false;
        h.take = Link::Take::No;
        why_ = link_.guest().on && nowMs - link_.guest().atMs < kStopMs ? "the timer could not end the friend's round" : "the timer does not answer: it may be off or out of reach";
    }
}

// The timer keeps the name for others to see. Told after each start of this
// one as well: it may have changed while the timer was off.
void Pairs::tellOwner(Held& h, Link& link, uint32_t nowMs) {
    if (!h.ownerDue || active() || link.waits(gate::kCmdOwner)) return;
    if (h.ownerSent && !link.failed(gate::kCmdOwner)) {
        h.ownerDue = h.ownerSent = false;
        return;
    }
    if ((h.ownerSent && nowMs - h.ownerMs < kOwnerAgainMs) || !link.linkUp(nowMs) || link.raceHold()) return;
    h.ownerSent = link.command(gate::kCmdOwner, (const uint8_t*)owner_, (uint8_t)strlen(owner_), nowMs, true);
    h.ownerMs = nowMs;
}

// It is asked until it says the same: it begins a new session then.
void Pairs::tellOnlyOwn(Held& h, Link& link, uint32_t nowMs) {
    if (!h.mine || h.guest.on || h.onlyOwn < 0 || (h.onlyOwn == 1) == onlyOwn_ || active() || link.waits(gate::kCmdOnlyOwn) || (h.onlySent && nowMs - h.onlyMs < kOwnerAgainMs) ||
        !link.linkUp(nowMs) || !link.roleKnown() || link.raceHold())
        return;
    const uint8_t on = onlyOwn_;
    h.onlySent = link.command(gate::kCmdOnlyOwn, &on, 1, nowMs, true);
    h.onlyMs = nowMs;
}

// The channel of its own timers, as one radio follows them all (crew.h): that
// of most of them, and of the one in use among equals. 0: it has none.
uint8_t Pairs::ownChannel() const {
    unsigned on[pairing::kChannels] = {};
    for (unsigned k = 0; k < kTimers; ++k) {
        const Held& h = held_[k];
        if (h.is == Held::Is::Good && h.mine) on[h.record.channel] += k == use_ ? 3 : 2;
    }
    uint8_t best = 0;
    for (uint8_t c = 1; c < pairing::kChannels; ++c)
        if (on[c] > on[best]) best = c;
    return best;
}

// Where more of this one's other timers are than where the one in use is. 0:
// it is right where it is. Each move makes a larger group of them, so there is
// an end to it.
uint8_t Pairs::betterChannel(uint32_t nowMs) const {
    unsigned on[pairing::kChannels] = {};
    bool heard[pairing::kChannels] = {};
    for (unsigned k = 0; k < kTimers; ++k) {
        const Held& h = held_[k];
        if (k == use_ || h.is != Held::Is::Good || !h.mine || h.to) continue;
        ++on[h.record.channel];
        heard[h.record.channel] |= h.heard && nowMs - h.heardMs < kHeardMs;
    }
    const uint8_t here = held_[use_].record.channel;
    uint8_t best = here;
    for (uint8_t c = 1; c < pairing::kChannels; ++c)
        if (on[c] > on[best] && (heard[c] || !heard[here])) best = c;
    return best == here ? 0 : best;
}

// The one in use has answered there: that is its channel. False if it could not be stored.
bool Pairs::foundOn(uint8_t channel, uint32_t nowMs) {
    Held& h = held_[use_];
    const uint8_t was = h.record.channel, to = h.to;
    h.record.channel = channel, h.to = 0;
    if (!save(use_, h)) {
        h.record.channel = was, h.to = to;
        why_ = kNotStored;
        onMs_ = nowMs;   // again after its next answer
        return false;
    }
    telling_ = false;
    look(On::Own, nowMs);
    expected_ = On::Own;
    return true;
}

void Pairs::followMove(uint32_t nowMs) {
    Held& h = held_[use_];
    if (link_.linkUp(nowMs)) h.heard = h.met = true, h.heardMs = nowMs;
    if (active() || forgetting_ || away_ || newly_) {
        newly_ = false;
        steadyMs_ = nowMs;
        return;
    }
    const bool other = on_ == On::Other, heard = on_ != On::Common && link_.answeredOn(khzOn(on_), onMs_);
    if (telling_) {
        steadyMs_ = nowMs;
        if (!link_.queued(gate::kCmdMove)) {
            // Carried out, refused or given up: whether it answers there tells.
            telling_ = false;
            other_ = h.to;
            look(On::Other, nowMs);
            return;
        }
        // Its answer may have been the one that was lost.
        if (!other) return;
    }
    if (heard && (other || h.to)) {
        const uint8_t to = h.to;
        if (foundOn(other ? other_ : h.record.channel, nowMs) && to) {
            triedMs_ = nowMs, triedBoot_ = link_.boot();
            pauseMs_ = other ? 0 : !pauseMs_ ? kMoveAgainMs : pauseMs_ < kMoveAgainMaxMs / 2 ? 2 * pauseMs_ : kMoveAgainMaxMs;
        }
        steadyMs_ = nowMs;
        return;
    }
    const uint8_t to = h.to ? 0 : betterChannel(nowMs);
    if (!to || !mayMove_ || stopping_ || besideFlown_ || besideNear_ || on_ != On::Own || !h.mine || !link_.roleKnown() || link_.visits() || link_.guest().on ||
        !link_.linkUp(nowMs) || link_.silent() > 1 || link_.flown(nowMs) || link_.pendingCommands() || link_.raceHold() || link_.olderComing()) {
        steadyMs_ = nowMs;
        return;
    }
    if (link_.boot() != triedBoot_) pauseMs_ = 0;
    if (nowMs - steadyMs_ < kSteadyMs || (pauseMs_ && nowMs - triedMs_ < pauseMs_)) return;
    h.to = to;
    onMs_ = nowMs;
    if (save(use_, h)) {
        telling_ = link_.command(gate::kCmdMove, &to, 1, nowMs);
        return;
    }
    h.to = 0;
    why_ = kNotStored;
    triedMs_ = nowMs, triedBoot_ = link_.boot(), pauseMs_ = kMoveAgainMs;
}

// The rows are the same and the channels listened to: the quietest one for its
// first timer.
void Pairs::add(uint32_t nowMs) {
    uint8_t at;
    random_(&at, 1);
    uint8_t best = ownChannel();
    const bool own = best;
    for (unsigned i = 0; !own && i < pairing::kChannels - 1; ++i) {   // from any of them, so equal ones are shared out
        const uint8_t c = (uint8_t)(1 + (at + i) % (pairing::kChannels - 1));
        if (!best || heard_[c] < heard_[best]) best = c;
    }
    wanted_ = false;
    if (!exchange_.rowLeftMs(nowMs)) return;   // too late: poll() says so
    Held made;
    made.is = Held::Is::Good;
    made.record.pair = exchange_.pair();
    made.record.id = exchange_.id();
    made.record.channel = best;
    if (save(kPending, made)) {
        pending() = made;
        adding_ = true;
        addMs_ = nowMs;
        exchange_.add(best, nowMs);
    } else {
        why_ = "the base station could not store the pair";
        exchange_.stop();
    }
    made.clear();
}

// A friend's needs no comparing. Its channel is where this one's own timers
// are, if they answer, as there is one radio for all; else it stays where it is.
void Pairs::join(uint32_t nowMs) {
    const uint8_t own = linked_ && (paired() ? held_[use_].mine : aside_ < kTimers) ? ownChannel() : 0;
    Held& made = pending();
    made.clear();
    made.is = Held::Is::Good;
    made.mine = false;
    made.record.pair = exchange_.pair();
    made.record.id = exchange_.id();
    made.record.channel = own ? own : joinOn_ ? joinOn_ : 1;
    for (const Near& n : near_)
        if (n.id == made.record.id) snprintf(made.owner, sizeof made.owner, "%s", n.is.owner);
    adding_ = true;
    addMs_ = nowMs;
    exchange_.add(made.record.channel, nowMs);
}

// Its own that was in use before, else another of its own; never a friend's by itself.
void Pairs::useNext() {
    unsigned k = before_ ? placeOf(before_) : kTimers;
    if (k == kTimers || !held_[k].mine)
        for (k = 0; k < kTimers && (held_[k].is != Held::Is::Good || !held_[k].mine);) ++k;
    if (k < kTimers) keep_.saveUse((uint8_t)k);   // not stored: begin() finds one
    use(k);
}

// Forgotten here. After the one in use another takes its place.
bool Pairs::drop(unsigned place) {
    if (held_[place].mine && !keep_.save(place, nullptr, 0)) return false;
    held_[place].clear();
    if ((place == use_ || place == aside_) && back_ == kTimers) useNext();
    return true;
}

uint32_t Pairs::khz(bool fast, bool away, bool moving, uint32_t nowMs) {
    follow(nowMs);
    const uint32_t khz = choose(fast, away, moving, nowMs);
    link_.tuned(khz, nowMs);
    return khz;
}

// After where it should be: the others in turn.
Pairs::On Pairs::nextLook(bool lost) {
    const Held& h = held_[use_];
    do looked_ = (On)(((unsigned)looked_ + 1) % 3);
    while (looked_ == expected_ || (looked_ == On::Other && !h.to && !lost));
    if (looked_ != On::Other) return looked_;
    if (!lost) other_ = h.to;
    else do other_ = other_ % (pairing::kChannels - 1) + 1;
    while (other_ == h.record.channel);
    return looked_;
}

uint32_t Pairs::choose(bool fast, bool away, bool moving, uint32_t nowMs) {
    link_.seeking(paired() && moving);
    if (active() && !busy()) return khz_ = pairing::khz(around_.channel(nowMs));
    if (active()) {
        if (!joining_ && exchange_.state() == State::Row && listenOn_ < pairing::kChannels) return khz_ = pairing::khz(listenOn_);
        return khz_ = pairing::khz(exchange_.channel(nowMs));
    }
    if (!paired()) return khz_ = pairing::khz(0);
    if (away != away_) {
        away_ = away;
        expected_ = away ? On::Common : On::Own;
        look(expected_, nowMs);
    }
    if (fast) return khz_ = pairing::khz(0);
    if (besideNear_) return khz_ = pairing::khz(channel());
    if (link_.awaiting() || besideAwaits_) return khz_;
    const unsigned silent = link_.silent();
    if (!silent) lookedFrom_ = 0, expected_ = on_;   // heard here, or not looked for yet
    if (silent < lookedFrom_) lookedFrom_ = 0;
    if (silent >= kGonePolls) expected_ = away_ ? On::Common : On::Own;
    const bool aside = besideUp_ && silent >= kBesideTries;
    // Away from its own channel it does not hear whose turn it is there.
    const Held& h = held_[use_];
    const bool left = moving || h.to;   // maybe: that the link is down need not be waited for
    // One that has a guest listens for a moment only, on either.
    const unsigned polls = on_ != expected_ ? on_ == On::Other && h.to && link_.taking() != Link::Take::No ? kStopPolls : 1 : moving ? kMovingPolls : link_.taking() != Link::Take::No ? kStopPolls
                           : aside && link_.guest().on ? kGuestBeside : aside && !link_.ring().others(nowMs) ? 1 : left ? kMovingPolls : kLookPolls;
    if (silent - lookedFrom_ >= polls && (left || !link_.linkUp(nowMs))) {
        look(on_ != expected_ ? expected_ : nextLook(silent >= kLostPolls && silent % kLostPolls < kLostLooks && h.mine && !moving && !away_), nowMs);
        lookedFrom_ = silent;
    }
    // One that has a guest answers where that one is: that is no place to stay,
    // as the others held here are not asked from there.
    const bool stays = !link_.guest().on && (!besideUp_ || !silent || moving);
    const bool there = on_ != On::Own && (stays || (link_.due(nowMs) && !link_.hushed()));
    return khz_ = khzOn(there ? on_ : On::Own);
}

const char* Pairs::forget(const char* form, uint32_t nowMs) {
    long alone = 0, unread = 0;
    formInt(form, "alone", &alone);
    formInt(form, "damaged", &unread);
    if (unread) {
        for (unsigned k = 0; k < kTimers; ++k)
            if (held_[k].is == Held::Is::Damaged && !drop(k)) return kNotStored;
        if (!paired()) useNext();
        return nullptr;
    }
    const unsigned k = placeIn(form);
    if (k == kTimers) return kNotHeld;
    stepId_ = held_[k].record.id;
    if (alone || (!held_[k].mine && nowMs - held_[k].heardMs >= kForgetMs)) return drop(k) ? nullptr : kNotStored;
    if (held_[k].guest.on) return Link::kGuestThere;
    if (k != use_) {
        back_ = paired() ? use_ : aside_ != k ? aside_ : kTimers;
        use(k);
    }
    forgetting_ = true, asked_ = false;
    forgetMs_ = nowMs;
    return nullptr;
}

const char* Pairs::take(const char* form, Link::Take how, uint32_t nowMs) {
    const unsigned k = placeIn(form);
    if (k == kTimers) return kNotHeld;
    if (!held_[k].mine) return Link::kOwners;
    if (k != use_) {
        if (!keep_.saveUse((uint8_t)k)) return kNotStored;
        use(k);
    }
    stepId_ = held_[k].record.id;
    held_[k].take = how;
    link_.takeBack(how);
    stopping_ = true;
    stopMs_ = nowMs;
    return nullptr;
}

// Be the guest of a friend's timer. One held here that does not answer any
// more, and has no guest, is asked anew.
const char* Pairs::visit(uint32_t id, uint32_t nowMs) {
    if (onlyOwn_) return "this base station keeps to its own timers";
    const unsigned k = placeOf(id);
    if (k < kTimers && (held_[k].mine || nowMs - held_[k].heardMs < kLookAfterMs)) return "this base station has it already: use it";
    if (k == kTimers && emptyPlace() == kTimers) return kFull;
    if (pending().is == Held::Is::Good) return kMaybeAdded;
    const Near* n = nearOf(id, nowMs);
    if (!n)   // the page shows it for as long as the search it was found in
        if (const pairing::Found* f = foundOf(id)) note(*f, nowMs), n = nearOf(id, nowMs);
    if (!n) return "it was not heard lately: look for it first";
    if (!n->is.guests) return kTooOld;
    if (!n->alone()) return text(n->is.no);
    joining_ = true;
    joinOn_ = n->is.channel;
    stepId_ = id;
    exchange_.start(id, joinOn_, nowMs);
    return nullptr;
}

const char* Pairs::name(const char* form) {
    char text[pairing::kOwnerBytes + 1] = "";
    const unsigned k = placeIn(form);
    if (k == kTimers) return kNotHeld;
    if (!formText(form, "name", text, sizeof text) || !pairing::goodName(text)) return kNameRule;
    char was[sizeof text];
    memcpy(was, held_[k].name, sizeof was);
    memcpy(held_[k].name, text, sizeof text);
    if (save(k, held_[k])) return nullptr;
    memcpy(held_[k].name, was, sizeof was);
    return kNotStored;
}

const char* Pairs::blink(uint32_t id, uint32_t nowMs) {
    // A new pair takes the place of the one held or pending, and nobody else
    // has that key. Whoever is at the page gives it up, never the search: what
    // it heard, as that the timer is free, may be somebody else's word.
    if (placeOf(id) < kTimers) return "this base station has it already: use it, or forget it here first";
    if (emptyPlace() == kTimers) return kFull;
    if (pending().is == Held::Is::Good) return kMaybeAdded;
    if (const pairing::Found* f = foundOf(id))
        if (f->owned) return "it has an owner: use it without adding it";
    stepId_ = id;
    exchange_.start(id, 0, nowMs);
    return nullptr;
}

const char* Pairs::act(const char* form, const char* hold, uint32_t nowMs) {
    char what[8] = "";
    long alone = 0;
    uint32_t id = 0;
    formText(form, "do", what, sizeof what);
    formInt(form, "alone", &alone);
    const auto is = [&](const char* k) { return !strcmp(what, k); };
    if (looks_) around_.stop(), looks_ = false;   // whoever is here goes first
    if (is("cancel")) {
        if (joining_) pending().clear();
        if (alone && pending().is != Held::Is::Empty) {
            if (!keep_.save(kPending, nullptr, 0)) return kNotStored;
            pending().clear();
        }
        exchange_.stop();
        if (paired()) held_[use_].take = Link::Take::No;
        adding_ = joining_ = stopping_ = false;
        if (forgetting_ && !asked_) endForgetting(nullptr);
        why_ = nullptr;
        return nullptr;
    }
    if (is("owner")) {
        char name[pairing::kOwnerBytes + 1] = "";
        if (!formText(form, "name", name, sizeof name) || !pairing::goodName(name)) return kNameRule;
        if (!keep_.saveOwner(name)) return kNotStored;
        snprintf(owner_, sizeof owner_, "%s", name);
        for (Held& h : held_) h.ownerDue = true, h.ownerSent = false;
        return nullptr;
    }
    if (is("name")) return this->name(form);
    if (is("only")) {
        long on = -1;
        if (!formInt(form, "on", &on) || on < 0 || on > 1) return "need on=0 or 1";
        if (!keep_.saveOnlyOwn(on)) return kNotStored;
        onlyOwn_ = on;
        for (Held& h : held_) h.onlySent = false;
        return nullptr;
    }
    if (!is("add") && !is("find") && !is("blink") && !is("use") && !is("aside") && !is("guest") && !is("take") && !is("stop") && !is("forget"))
        return "need do=find, blink, add, guest, cancel, use, aside, take, stop, forget, only, name or owner";
    if (!hold) hold = link_.raceHold(nowMs);
    if (!hold && others_ && !is("use")) hold = others_->raceHold(nowMs);
    if (hold) return hold;
    if (adding_ || joining_) return "a timer is still being added";
    if (forgetting_ || stopping_) return "the timer is still being asked";
    if (is("add")) {
        if (exchange_.state() == State::Row) {
            wanted_ = true;
        } else if (pending().is == Held::Is::Good) {
            why_ = nullptr;
            adding_ = true;
            addMs_ = nowMs;
            stepId_ = pending().record.id;
            exchange_.resume(pending().record.pair, pending().record.id, pending().record.channel, nowMs);
        } else {
            return "no row of colours to add";
        }
        return nullptr;
    }
    why_ = nullptr;
    if (is("find")) {
        noted_ = 0;
        exchange_.find(nowMs);
        return nullptr;
    }
    if (is("blink")) return idFrom(form, &id) ? blink(id, nowMs) : "need id";
    if (is("guest")) return idFrom(form, &id) ? visit(id, nowMs) : "need id";
    exchange_.stop();
    if (is("forget")) return forget(form, nowMs);
    if (is("use")) {
        if (!idFrom(form, &id)) return "need id";
        const unsigned k = placeOf(id);
        if (k == kTimers) return kNotHeld;
        if (k == use_) return nullptr;
        if (held_[k].mine && !keep_.saveUse((uint8_t)k)) return kNotStored;
        use(k);
        return nullptr;
    }
    if (is("aside")) {
        if (!paired() && aside_ == kTimers) return "no timer is in use";
        if (paired()) {
            const unsigned k = use_;
            use(kTimers);
            aside_ = k;
            updated_ = false;
        }
        asideMs_ = nowMs;
        return nullptr;
    }
    return take(form, is("take") ? Link::Take::AfterRound : Link::Take::Now, nowMs);
}

int Pairs::api(const char* method, const char* form, const char* against, uint32_t nowMs, char* out, size_t cap, size_t* len) {
    follow(nowMs);
    TextOut j{out, cap};
    if (!strcmp(method, "POST")) {
        const char* why = act(form, against, nowMs);
        if (why) j.add("{\"ok\":false,\"error\":\"%s\"}", why);
        else j.add("{\"ok\":true}");
        *len = j.length();
        return why ? 400 : 200;
    }
    static const char* const kSteps[] = {"idle", "finding", "exchanging", "row", "adding", "added", "failed"};
    const State s = exchange_.state();
    const char *step = kSteps[(unsigned)s], *why = why_;
    if (forgetting_ || stopping_) step = stopping_ ? "stopping" : "forgetting";
    else if (joining_) step = "joining";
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
    const auto idOrNull = [&](bool there, uint32_t id) {
        if (there) j.add("\"%08lX\"", (unsigned long)id);
        else j.add("null");
    };
    const Held* h = paired() ? &held_[use_] : nullptr;
    j.add("{\"ok\":true,\"state\":\"%s\",\"id\":", h ? "paired" : closed() ? "damaged" : "unpaired");
    idOrNull(h, h ? h->record.id : 0);
    j.add(",\"khz\":%lu,\"owner\":\"%s\",\"pending\":", (unsigned long)pairing::khz(h ? h->record.channel : 0), owner_);
    idOrNull(pending().is == Held::Is::Good && pending().mine, pending().record.id);
    j.add(",\"damaged\":%u,\"step_id\":", damaged());
    idOrNull(stepId_ && strcmp(step, "idle") && strcmp(step, "finding"), stepId_);
    j.add(",\"step\":\"%s\",\"why\":", step);
    if (why) j.add("\"%s\"", why);
    else j.add("null");
    j.add(",\"timers\":[");
    const char* comma = "";
    for (unsigned k = 0; k < kTimers; ++k) {
        const Held& t = held_[k];
        if (t.is != Held::Is::Good) continue;
        j.add("%s{\"id\":\"%08lX\",\"name\":\"%s\",\"use\":%s,\"mine\":%s,\"owner\":\"%s\",\"only_own\":%s,", comma, (unsigned long)t.record.id, t.name,
            k == use_ ? "true" : "false", t.mine ? "true" : "false", t.owner, t.onlyOwn < 0 ? "null" : t.onlyOwn ? "true" : "false");
        Timer is;
        timer(k, &is);
        guestOf(j, is, nowMs);
        j.add("}");
        comma = ",";
    }
    j.add("],\"found\":[");
    for (unsigned i = 0; i < exchange_.found(); ++i) {
        const pairing::Found& f = exchange_.at(i);
        const unsigned k = placeOf(f.id);
        // A friend's that is used now says that it has a guest.
        const bool held = k < kTimers && (held_[k].mine || nowMs - held_[k].heardMs < kFriendLostMs);
        const bool alone = f.guests && f.no == pairing::No::None;
        j.add("%s{\"id\":\"%08lX\",\"rssi\":%d,\"state\":\"%s\",\"no\":", i ? "," : "", (unsigned long)f.id, (int)f.rssi,
            !f.owned ? "free" : held ? "mine" : alone ? "alone" : "busy");
        if (const char* no = held ? nullptr : f.owned && !f.guests ? kTooOld : text(f.no)) j.add("\"%s\"", no);
        else j.add("null");
        j.add(",\"owner\":\"%s\"}", f.owner);
    }
    char row[pairing::kRowText] = "null";
    if (s == State::Row) pairing::text(exchange_.row(), row);
    j.add("],\"older\":%s,\"row\":%s,\"row_ms\":%lu,\"left_s\":%lu,\"aside\":", exchange_.older() ? "true" : "false", row, (unsigned long)exchange_.rowAgeMs(nowMs),
        (unsigned long)((exchange_.rowLeftMs(nowMs) + 999) / 1000));
    const uint32_t waited = nowMs - asideMs_;   // longer than kAsideMs while the simulator has the radio
    if (aside_ < kTimers) j.add("{\"id\":\"%08lX\",\"left_s\":%lu}", (unsigned long)held_[aside_].record.id, (unsigned long)(waited < kAsideMs ? (kAsideMs - waited + 999) / 1000 : 0));
    else j.add("null");
    j.add(",\"only_own\":%s}", onlyOwn_ ? "true" : "false");
    *len = j.length();
    return j.full ? 500 : 200;
}

}  // namespace base
