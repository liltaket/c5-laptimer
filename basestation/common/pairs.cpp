#include "pairs.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <initializer_list>

#include "../../firmware/src/third_party/monocypher/monocypher.h"

namespace base {
namespace {

constexpr uint8_t kBorrowed = 1, kKept = 2;   // in what is stored
constexpr unsigned kToShift = 2;              // and above them Held::to
static_assert(pairing::kChannels <= 4, "two bits");
constexpr char kNotStored[] = "the base station could not store it", kNotHeld[] = "not paired with it",
               kNameRule[] = "need name: 24 bytes at most, without quotes or &";

static_assert(gate::kLentName == pairing::kOwnerBytes);

const char* text(pairing::No no) {
    switch (no) {
    case pairing::No::None: return nullptr;
    case pairing::No::Paired: return "it has an owner: they can open it for you on its own page";
    case pairing::No::Round: return "a round is on";
    case pairing::No::Trial: return "it is being updated";
    case pairing::No::Storage: return "it could not store the pair";
    case pairing::No::Dark: return "its lights have no power: plug it in, or press Pair on its own page";
    case pairing::No::Busy: return "another base station is adding it";
    case pairing::No::Soon: return "it was just tried: again in a minute or two";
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
    *t = {h.record.id, h.name, &h.record.pair, h.record.channel, place == use_};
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
    uint8_t stored[kStored] = {}, record[pairing::kRecordBytes];
    pairing::write(h.record, record);
    memcpy(stored, record, sizeof record);
    stored[sizeof record] = (h.borrowed ? kBorrowed : 0) | (h.kept ? kKept : 0) | h.to << kToShift;
    memcpy(stored + sizeof record + 1, h.owner, strlen(h.owner));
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
    use_ = place;
    aside_ = kTimers;
    taking_ = telling_ = false;
    on_ = expected_ = On::Own;
    looked_ = On::Common;
    pauseMs_ = 0;
    newly_ = true;
    if (followed) lookedFrom_ = link_.silent();   // on its own channel so far
    else if (paired()) link_.pair(held_[place].record.pair, random_, held_[place].record.id);
    else link_.unpair();
}

void Pairs::updating(bool active, bool done, uint32_t nowMs) {
    if (aside_ == kTimers) return;
    if (active) updated_ = true;
    if (active || this->active() || adding_ || link_.raceHold(nowMs)) asideMs_ = nowMs;
    else if ((updated_ && done) || nowMs - asideMs_ >= kAsideMs) use(aside_);
}

void Pairs::begin(uint32_t nowMs) {
    keep_.loadOwner(owner_);
    if (!pairing::goodName(owner_)) owner_[0] = 0;
    for (unsigned k = 0; k < kPlaces; ++k) {
        Held& h = held_[k];
        uint8_t stored[kStored] = {};
        const size_t n = keep_.load(k, stored);
        if (n) h.is = n == kStored && pairing::read(stored, pairing::kRecordBytes, h.record) ? Held::Is::Good : Held::Is::Damaged;
        if (h.is == Held::Is::Good) {
            const uint8_t* at = stored + pairing::kRecordBytes;
            h.borrowed = *at & kBorrowed, h.kept = *at & kKept, h.to = *at >> kToShift & 3;
            memcpy(h.owner, ++at, pairing::kOwnerBytes);
            memcpy(h.name, at + pairing::kOwnerBytes, pairing::kOwnerBytes);
            for (char* text : {h.owner, h.name})
                if (!pairing::goodName(text)) text[0] = 0;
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
        exchange_.resume(pending().record.pair, pending().record.id, pending().record.channel, nowMs);
    } else if (pending().is == Held::Is::Damaged) {
        why_ = "a timer was being added, but its pair cannot be read: add it again";
    }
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

void Pairs::followLinked(uint32_t nowMs) {
    if (active() || adding_ || aside_ < kTimers) awayMs_ = nowMs;
    else if (link_.linkUp(nowMs)) linked_ = true;
    else if (nowMs - awayMs_ >= kBackMs) linked_ = false;
}

void Pairs::follow(uint32_t nowMs) {
    followLinked(nowMs);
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
        answers_ = pending().record.id;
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
            const unsigned was = paired() ? use_ : aside_;
            const bool stays = was < kTimers && was != k && linked_;
            keep_.save(kPending, nullptr, 0);   // still there after a restart: begin() sees that it is done
            if (!stays && !keep_.saveUse((uint8_t)k)) why_ = "the timer is added, but the base station could not store that it is the one in use: choose it again";
            held_[k].clear();
            held_[k] = pending();
            pending().clear();
            if (!stays) use(k);
            else if (!paired()) use(was);
        }
    }
    if (adding_ && nowMs - addMs_ >= kAddForMs) {
        adding_ = false;
        why_ = exchange_.refusal() != pairing::No::None ? text(exchange_.refusal()) : "the timer did not confirm it";
        exchange_.stop();
    }
    if (paired()) followRole(use_, link_), followMove(nowMs);
    followForgetting(nowMs);
    followTaking(nowMs);
    if (paired()) tellOwner(held_[use_], link_, nowMs);
}

void Pairs::heard(unsigned place, Link& link, uint32_t nowMs) {
    Held& h = held_[place];
    h.heard = true, h.heardMs = nowMs;
    followRole(place, link);
    tellOwner(h, link, nowMs);
}

// The timer knows whose it is: an owner may have gone since it was borrowed.
void Pairs::followRole(unsigned place, const Link& link) {
    Held& h = held_[place];
    h.lent = link.lent().on ? link.lent() : link.boot() ? Link::Lent() : h.lent;
    if (!link.roleKnown() || (link.borrowed() == h.borrowed && link.kept() == h.kept)) return;
    h.borrowed = link.borrowed(), h.kept = link.kept();
    if (!h.borrowed) h.owner[0] = 0;
    if (!save(place, h)) why_ = kNotStored;
}

// The timer in use is told once it answers.
void Pairs::followForgetting(uint32_t nowMs) {
    if (!forgetting_) return;
    static const char kSilent[] = "the timer did not answer: it may still hold the pair";
    if (!asked_) {
        if (link_.lent().on) endForgetting("it is lent: take it back first");
        else if (link_.linkUp(nowMs)) asked_ = link_.command(gate::kCmdUnpair, nullptr, 0, nowMs, true);
        else if (nowMs - forgetMs_ >= kForgetMs) endForgetting(kSilent);
    } else if (!link_.waits(gate::kCmdUnpair)) {
        if (link_.failed(gate::kCmdUnpair)) endForgetting(kSilent);
        else endForgetting(drop(use_) ? nullptr : "the base station could not forget the pair");
    }
}

void Pairs::endForgetting(const char* why) {
    forgetting_ = asked_ = false;
    if (why) why_ = why;
    if (back_ < kTimers && back_ != use_) use(back_);
    back_ = kTimers;
}

void Pairs::followTaking(uint32_t nowMs) {
    if (!taking_) return;
    if (!link_.taking()) {
        taking_ = false;
    } else if (nowMs - takeMs_ >= kTakeMs) {
        taking_ = false;
        link_.takeBack(false);
        why_ = link_.lent().on && nowMs - link_.lent().atMs < kTakeMs ? "the timer could not end the loan" : "the timer does not answer: it may be off or out of reach";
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

// The channel of its own timers, as one radio follows them all (crew.h): that
// of most of them, and of the one in use among equals. 0: it has none.
uint8_t Pairs::ownChannel() const {
    unsigned on[pairing::kChannels] = {};
    for (unsigned k = 0; k < kTimers; ++k) {
        const Held& h = held_[k];
        if (h.is == Held::Is::Good && !h.borrowed) on[h.record.channel] += k == use_ ? 3 : 2;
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
        if (k == use_ || h.is != Held::Is::Good || h.borrowed || h.to) continue;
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
    if (link_.linkUp(nowMs)) held_[use_].heard = true, held_[use_].heardMs = nowMs;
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
    if (!to || !mayMove_ || taking_ || besideFlown_ || besideNear_ || on_ != On::Own || h.borrowed || !link_.roleKnown() || link_.borrowed() || link_.lent().on ||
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
    if (const pairing::Found* f = foundOf(made.record.id)) {
        made.borrowed = f->owned;   // a new owner is not kept yet
        if (f->owned) snprintf(made.owner, sizeof made.owner, "%s", f->owner);
    }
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

void Pairs::useNext() {
    unsigned k = 0;
    while (k < kTimers && held_[k].is != Held::Is::Good) ++k;
    if (k < kTimers) keep_.saveUse((uint8_t)k);   // not stored: begin() finds one
    use(k);
}

// Forgotten here. After the one in use another takes its place.
bool Pairs::drop(unsigned place) {
    if (!keep_.save(place, nullptr, 0)) return false;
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
    if (active()) {
        if (exchange_.state() == State::Row && listenOn_ < pairing::kChannels) return khz_ = pairing::khz(listenOn_);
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
    // One that is lent listens for a moment only, on either.
    const unsigned polls = on_ != expected_ ? on_ == On::Other && h.to && link_.taking() ? kTakePolls : 1 : moving ? kMovingPolls : link_.taking() ? kTakePolls
                           : aside && link_.lent().on ? kLentBeside : aside && !link_.ring().others(nowMs) ? 1 : left ? kMovingPolls : kLookPolls;
    if (silent - lookedFrom_ >= polls && (left || !link_.linkUp(nowMs))) {
        look(on_ != expected_ ? expected_ : nextLook(silent >= kLostPolls && silent % kLostPolls < kLostLooks && !h.borrowed && !moving && !away_), nowMs);
        lookedFrom_ = silent;
    }
    // One that is lent answers where the borrower is: that is no place to stay,
    // as the others held here are not asked from there.
    const bool stays = !link_.lent().on && (!besideUp_ || !silent || moving);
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
    if (alone) return drop(k) ? nullptr : kNotStored;
    if (held_[k].lent.on) return "it is lent: take it back first";
    if (k != use_) {
        back_ = paired() ? use_ : aside_ != k ? aside_ : kTimers;
        use(k);
    }
    forgetting_ = true, asked_ = false;
    forgetMs_ = nowMs;
    return nullptr;
}

const char* Pairs::take(const char* form, uint32_t nowMs) {
    const unsigned k = placeIn(form);
    if (k == kTimers) return kNotHeld;
    if (held_[k].borrowed) return "it is borrowed: give it back with do=forget";
    if (k != use_) {
        if (!keep_.saveUse((uint8_t)k)) return kNotStored;
        use(k);
    }
    link_.takeBack(true);
    taking_ = true;
    takeMs_ = nowMs;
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
    if (emptyPlace() == kTimers) return "it holds eight timers, the most it can: forget one first";
    if (pending().is == Held::Is::Good) return "a timer may have been added: add it again or give it up first";
    exchange_.start(id, nowMs);
    return nullptr;
}

const char* Pairs::act(const char* form, const char* hold, uint32_t nowMs) {
    char what[8] = "";
    long alone = 0;
    uint32_t id = 0;
    formText(form, "do", what, sizeof what);
    formInt(form, "alone", &alone);
    const auto is = [&](const char* k) { return !strcmp(what, k); };
    if (is("cancel")) {
        if (alone && pending().is != Held::Is::Empty) {
            if (!keep_.save(kPending, nullptr, 0)) return kNotStored;
            pending().clear();
        }
        exchange_.stop();
        link_.takeBack(false);
        adding_ = taking_ = false;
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
    if (!is("add") && !is("find") && !is("blink") && !is("use") && !is("aside") && !is("take") && !is("forget"))
        return "need do=find, blink, add, cancel, use, aside, take, forget, name or owner";
    if (!hold) hold = link_.raceHold(nowMs);
    if (!hold && others_ && !is("use")) hold = others_->raceHold(nowMs);
    if (hold) return hold;
    if (adding_) return "a timer is still being added";
    if (forgetting_ || taking_) return "the timer is still being asked";
    if (is("add")) {
        if (exchange_.state() == State::Row) {
            wanted_ = true;
        } else if (pending().is == Held::Is::Good) {
            why_ = nullptr;
            adding_ = true;
            addMs_ = nowMs;
            exchange_.resume(pending().record.pair, pending().record.id, pending().record.channel, nowMs);
        } else {
            return "no row of colours to add";
        }
        return nullptr;
    }
    why_ = nullptr;
    if (is("find")) {
        answers_ = paired() && link_.linkUp(nowMs) && !link_.lent().on ? held_[use_].record.id : 0;
        exchange_.find(nowMs);
        return nullptr;
    }
    if (is("blink")) return idFrom(form, &id) ? blink(id, nowMs) : "need id";
    exchange_.stop();
    if (is("forget")) return forget(form, nowMs);
    if (is("use")) {
        if (!idFrom(form, &id)) return "need id";
        const unsigned k = placeOf(id);
        if (k == kTimers) return kNotHeld;
        if (k == use_) return nullptr;
        if (!keep_.saveUse((uint8_t)k)) return kNotStored;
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
    return take(form, nowMs);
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
    if (forgetting_ || taking_) step = taking_ ? "taking" : "forgetting";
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
        if (there) put("\"%08lX\"", (unsigned long)id);
        else put("%s", "null");
    };
    const Held* h = paired() ? &held_[use_] : nullptr;
    put("{\"ok\":true,\"state\":\"%s\",\"id\":", h ? "paired" : closed() ? "damaged" : "unpaired");
    idOrNull(h, h ? h->record.id : 0);
    put(",\"khz\":%lu,\"owner\":\"%s\",\"pending\":", (unsigned long)pairing::khz(h ? h->record.channel : 0), owner_);
    idOrNull(pending().is == Held::Is::Good, pending().record.id);
    put(",\"damaged\":%u,\"step\":\"%s\",\"why\":", damaged(), step);
    if (why) put("\"%s\"", why);
    else put("%s", "null");
    put("%s", ",\"timers\":[");
    const char* comma = "";
    for (unsigned k = 0; k < kTimers; ++k) {
        const Held& t = held_[k];
        if (t.is != Held::Is::Good) continue;
        put("%s{\"id\":\"%08lX\",\"name\":\"%s\",\"use\":%s,\"borrowed\":%s,\"kept\":%s,\"owner\":\"%s\",\"lent\":", comma, (unsigned long)t.record.id, t.name,
            k == use_ ? "true" : "false", t.borrowed ? "true" : "false", t.borrowed ? "null" : t.kept ? "true" : "false", t.owner);
        if (t.lent.on) put("{\"to\":\"%s\",\"round\":%s,\"age_s\":%lu}}", pairing::goodName(t.lent.to) ? t.lent.to : "",
                           t.lent.round ? "true" : "false", (unsigned long)((nowMs - t.lent.atMs) / 1000));
        else put("%s", "null}");
        comma = ",";
    }
    put("%s", "],\"found\":[");
    for (unsigned i = 0; i < exchange_.found(); ++i) {
        const pairing::Found& f = exchange_.at(i);
        const unsigned k = placeOf(f.id);
        const bool shut = f.no == pairing::No::Paired;
        put("%s{\"id\":\"%08lX\",\"rssi\":%d,\"state\":\"%s\",\"no\":", i ? "," : "", (unsigned long)f.id, (int)f.rssi,
            !f.owned ? "free" : k < kTimers && (!held_[k].borrowed || (shut && f.id == answers_)) ? "mine" : shut ? "locked" : "borrow");
        if (const char* no = text(f.no)) put("\"%s\"", no);
        else put("%s", "null");
        put(",\"owner\":\"%s\"}", f.owner);
    }
    char row[pairing::kRowText] = "null";
    if (s == State::Row) pairing::text(exchange_.row(), row);
    put("],\"older\":%s,\"row\":%s,\"row_ms\":%lu,\"left_s\":%lu,\"aside\":", exchange_.older() ? "true" : "false", row, (unsigned long)exchange_.rowAgeMs(nowMs),
        (unsigned long)((exchange_.rowLeftMs(nowMs) + 999) / 1000));
    const uint32_t waited = nowMs - asideMs_;   // longer than kAsideMs while the simulator has the radio
    if (aside_ < kTimers) put("{\"id\":\"%08lX\",\"left_s\":%lu}}", (unsigned long)held_[aside_].record.id, (unsigned long)(waited < kAsideMs ? (kAsideMs - waited + 999) / 1000 : 0));
    else put("%s", "null}");
    *len = full ? 0 : n;
    return full ? 500 : 200;
}

}  // namespace base
