#include "timer_end.h"

#include <stdio.h>
#include <string.h>

using gate::Refusal;

uint16_t TimerEnd::flewS(uint32_t nowMs) {
    if (guestSince_) return pairing::kNotFlown;
    rest_.guard(true);
    const gate::Pass* p = station_.next() != ownFrom_ ? station_.kept((uint16_t)(station_.next() - 1)) : nullptr;
    const uint32_t ms = p ? nowMs - p->ms : UINT32_MAX;
    rest_.guard(false);
    if (!p) return pairing::kNotFlown;
    const uint32_t s = (int32_t)ms < 0 ? 0 : ms / 1000;
    return s < pairing::kNotFlown ? (uint16_t)s : pairing::kNotFlown;
}

pairing::Keeper::Now TimerEnd::now(uint32_t nowMs) {
    using pairing::No;
    pairing::Keeper::Now n;
    n.updating = device_.updateMode();
    n.flewS = flewS(nowMs);
    uint32_t ms;
    n.no = n.updating || device_.onTrial() ? No::Trial : rest_.racing() || rest_.raceFrom(&ms) ? No::Round : rest_.dark() ? No::Dark : No::None;
    return n;
}

void TimerEnd::follow(uint32_t nowMs) {
    if (serves() == serves_) return;
    serves_ = serves();
    const bool guest = keeper_.guest();
    if (guest && !guestSince_) {
        const gate::State s = rest_.state();
        for (unsigned i = 0; i < gate::kSeats; ++i) own_[i] = s.slots[i];
    }
    guestSince_ = guest;
    guestMs_ = nowMs;
    settled_ = false, afresh_ = true;
    settle();
    rest_.guard(true);
    ownFrom_ = station_.next();
    station_.serve(guestSince_);
    rest_.guard(false);
}

bool TimerEnd::settle() {
    if (settled_) return true;
    if (afresh_ && told_) {   // also between two guests
        if (!rest_.guest(false)) return false;
        told_ = false;
    }
    afresh_ = false;
    if (guestSince_ && !rest_.guest(true)) return false;
    told_ = guestSince_;
    return settled_ = true;
}

// Whether that seat of the owner's is on still, wherever its channel is now.
bool TimerEnd::ownIsOn(unsigned seat, const gate::Slot (&now)[gate::kSeats]) const {
    for (const gate::Slot& s : now)
        if (s.on && s.mhz == own_[seat].mhz) return true;
    return false;
}

uint8_t TimerEnd::ownOff() {
    const gate::State s = rest_.state();
    uint8_t off = 0;
    for (unsigned i = 0; i < gate::kSeats; ++i)
        if (own_[i].on && !ownIsOn(i, s.slots)) off |= (uint8_t)(1u << i);
    return off;
}

uint8_t TimerEnd::channel(uint32_t nowMs) {
    settle();
    if (keeper_.guestOver(nowMs) && !rest_.racing()) {
        rest_.note(keeper_.back() ? "its owner has it back" : "its guest is gone");
        keeper_.endGuest(nowMs);
        follow(nowMs);
    }
    return keeper_.channel(device_.updateMode() || device_.onTrial(), nowMs);
}

bool TimerEnd::near(uint32_t nowMs) {
    if (near_ && (!mayBeNear() || (int32_t)(nowMs - nearFromMs_) >= nearHoldMs_)) near_ = false;
    return near_ && (int32_t)(nowMs - nearFromMs_) >= 0;
}

bool TimerEnd::goNear(const gate::Poll& q, uint32_t nowMs) {
    uint32_t from;
    uint16_t hold;
    if (!mayBeNear() || !gate::nearArgs(q, &from, &hold) || hold > kNearHoldMs) return false;
    if (!hold) {
        near_ = false;
        return true;
    }
    if (from - nowMs > kNearSoonMs && nowMs - from >= hold) return false;   // neither soon nor just begun
    near_ = true;
    nearFromMs_ = from;
    nearHoldMs_ = hold;
    return true;
}

TimerEnd::Heard TimerEnd::hears(const uint8_t* air, size_t n, uint8_t (&out)[sx::kMaxPayload], uint32_t nowMs) {
    Heard h;
    size_t m;
    const pairing::Keeper::Got got = keeper_.open(air, n, out, &m, now(nowMs), nowMs);
    follow(nowMs);   // that packet may have made a pair
    if (got == pairing::Keeper::Got::Send) {
        if (keeper_.hush(nowMs)) return h;
        h.n = m;
        h.poll = true;
        return h;
    }
    lorapkt::Packet d;
    if (got == pairing::Keeper::Got::Nothing || !lorapkt::decode(out, m, d)) {
        rest_.guard(true);
        station_.overhear(air, n, nowMs);
        rest_.guard(false);
        return h;
    }
    h.ours = true;
    gate::Poll q;
    uint8_t reply[sx::kMaxPayload];
    const bool polled = gate::decodePoll(d, q) && q.net == station_.net();
    if (polled && keeper_.hush(nowMs)) return h;
    // A poll of its owner's while there is a guest: they hear who has it. Asked
    // for, they have it back once the guest's round is over, or has been
    // stopped by them, and the guest has its passes.
    if (got == pairing::Keeper::Got::Call) {
        if (!polled) return h;
        h.poll = true;
        if (q.cmd == gate::kCmdTake) {
            const bool waits = q.argLen == 1 && q.args[0];
            if (rest_.racing() && !waits) rest_.stopRound();
            if (!rest_.racing()) keeper_.ownerBack(nowMs);
        }
        m = gate::encodeLent(q.net, station_.boot(), rest_.round(), keeper_.guestName(), ownOff(), seq_++, reply, sizeof reply);
        h.n = keeper_.close(reply, m, out, sizeof out);
        return h;
    }
    if (got == pairing::Keeper::Got::Was) {
        if (!polled) return h;
        h.poll = true;
        m = gate::encodeLent(q.net, station_.boot(), rest_.round(), keeper_.wasOther() ? "" : keeper_.owner(), keeper_.wasOther() ? gate::kLentOther : 0, seq_++, reply, sizeof reply);
        h.n = keeper_.close(reply, m, out, sizeof out);
        return h;
    }
    // The guest has every pass, and this is the last it hears.
    if (polled && keeper_.back()) {
        rest_.guard(true);
        station_.accept(q);
        const bool more = station_.waiting();
        rest_.guard(false);
        if (!more && keeper_.backFor(pairing::kBackLeastMs, nowMs)) {
            h.poll = true;
            m = gate::encodeLent(q.net, station_.boot(), gate::kRaceStopped, keeper_.owner(), 0, seq_++, reply, sizeof reply);
            h.n = keeper_.close(reply, m, out, sizeof out);
            rest_.note("its owner has it back");
            keeper_.endGuest(nowMs);
            follow(nowMs);
            return h;
        }
    }
    if (update(d, h, out, nowMs)) return h;
    // One that knows pairing has said so in the search (pairing.cpp).
    if (!polled || gate::asksOlder(q)) return h;
    h.poll = true;
    if (near(nowMs)) nearFromMs_ = nowMs;
    h.n = keeper_.close(reply, poll(q, reply, nowMs), out, sizeof out);
    return h;
}

// An update's piece or ack request for this timer: the ack goes back when due.
// True if it was one.
bool TimerEnd::update(const lorapkt::Packet& d, Heard& h, uint8_t (&out)[sx::kMaxPayload], uint32_t nowMs) {
    ota::Data piece;
    uint16_t net, boot;
    if (ota::decodeData(d, piece)) {
        // A paired timer's pieces have no tag (seal.h), so anybody can send one:
        // it gets no ack, and the update does not wait longer for it.
        const bool trusted = !keeper_.paired();
        if (piece.net != station_.net() || piece.boot != station_.boot() || !device_.piece(piece, trusted, nowMs) || !trusted) return true;
    } else if (ota::decodeAckReq(d, &net, &boot)) {
        if (net != station_.net() || boot != station_.boot()) return true;
        device_.ackRequested(nowMs);
    } else {
        return false;
    }
    uint8_t ack[sx::kMaxPayload];
    ota::Ack a = device_.ack(station_.net(), station_.boot());
    a.badCrc = rest_.badCrc();   // since the start: update mode's
    h.n = keeper_.close(ack, ota::encodeAck(a, seq_++, ack, sizeof ack), out, sizeof out);
    return true;
}

// A command of a poll: false if it could not be carried out now.
bool TimerEnd::execute(const gate::Poll& q, Refusal& why, uint32_t nowMs) {
    const bool updating = device_.updateMode(), ota = gate::otaCmd(q.cmd);
    // Not refused, which counts as done: the base station then forgets the
    // pair, or thinks that its name is here. It asks again, or gives up and
    // says so.
    if (updating && (q.cmd == gate::kCmdUnpair || q.cmd == gate::kCmdOwner)) return false;
    if (keeper_.guest() && !gate::forGuests(q.cmd)) {
        why = Refusal::Borrowed;
        return true;
    }
    if (q.cmd != gate::kCmdNone && !settle()) return false;
    // Nothing else runs in update mode; the reads are answered by the reply.
    if (updating && !ota && q.cmd != gate::kCmdGetSlots && q.cmd != gate::kCmdGetRace && q.cmd != gate::kCmdGetDetect) {
        why = Refusal::Updating;
        return true;
    }
    if (ota) {
        device_.command(q.cmd, q.args, q.argLen, nowMs);
        if (q.cmd == gate::kCmdOtaBegin && device_.info().state == ota::State::Restarting) rest_.updateComes();
        return true;
    }
    switch (q.cmd) {
    case gate::kCmdUnpair:   // done once the storage has it
        if (rest_.racing()) return false;
        if (keeper_.leave(nowMs)) return true;
        rest_.note("the pair could not be forgotten");
        return false;
    case gate::kCmdOwner: {
        char name[pairing::kOwnerBytes + 1] = "";
        if (q.argLen <= pairing::kOwnerBytes) memcpy(name, q.args, q.argLen);
        if (q.argLen > pairing::kOwnerBytes || !pairing::goodName(name)) {
            why = Refusal::BadArgs;
            return true;
        }
        return keeper_.setName(name);
    }
    case gate::kCmdOnlyOwn:
        if (q.argLen == 1 && q.args[0] <= 1) return keeper_.setOnlyOwn(q.args[0]);
        why = Refusal::BadArgs;
        return true;
    case gate::kCmdNear:
        if (!goNear(q, nowMs)) why = Refusal::BadArgs;
        return true;
    case gate::kCmdMove: {
        uint32_t ms;
        rest_.guard(true);
        const bool waiting = station_.waiting();
        rest_.guard(false);
        if (device_.onTrial()) why = Refusal::Updating;   // on everybody's channel
        else if (rest_.racing() || rest_.raceFrom(&ms)) why = Refusal::RoundOn;
        else if (waiting) why = Refusal::PassesWaiting;
        else if (q.argLen != 1 || !q.args[0] || q.args[0] >= pairing::kChannels) why = Refusal::BadArgs;
        else if (!keeper_.move(q.args[0])) why = Refusal::Failed;
        else near_ = false;
        return true;
    }
    case gate::kCmdTake: return true;   // done already, if there was a guest
    case gate::kCmdGetSaved:
    case gate::kCmdClearSaved: return saved(q, why);
    case gate::kCmdGetModes: {
        laps::Place at;
        if (!rest_.savesModes()) why = Refusal::Failed;
        else if (!gate::savedArgs(q, &at)) why = Refusal::BadArgs;
        else return havePage_ = rest_.modesPage(at, &page_);
        return true;
    }
    }
    return rest_.execute(q, why);
}

// The laps on its flash: read, or forgotten up to a place.
bool TimerEnd::saved(const gate::Poll& q, Refusal& why) {
    laps::Place at;
    uint16_t area;
    uint32_t ms;
    if (!rest_.savesLaps()) why = Refusal::Failed;
    else if (gate::savedArgs(q, &at)) return havePage_ = rest_.savedPage(at, &page_);
    else if (!gate::clearSavedArgs(q, &area, &at)) why = Refusal::BadArgs;
    else if (rest_.racing() || rest_.raceFrom(&ms)) why = Refusal::RoundOn;
    else if (!rest_.savedPage(0, &page_)) return false;
    else if (page_.area != area) why = Refusal::BadArgs;   // others than those here now
    else rest_.clearSaved(at);
    return true;
}

// A poll for this timer: its command carried out once, and the reply.
size_t TimerEnd::poll(const gate::Poll& q, uint8_t (&reply)[sx::kMaxPayload], uint32_t nowMs) {
    uint32_t fromMs;
    const bool race = rest_.raceFrom(&fromMs);
    rest_.guard(true);
    const bool fresh = station_.accept(q, race ? &fromMs : nullptr);
    rest_.guard(false);
    Refusal why = Refusal::None;
    havePage_ = false;
    const bool carried = fresh && execute(q, why, nowMs);
    if (why != Refusal::None) {
        char text[96];
        snprintf(text, sizeof text, "gate: command %u refused: %s", q.cmd, gate::refusalText(why));
        rest_.note(text);
    }
    gate::State s = rest_.state();
    // The oldest first.
    while (guestSince_ && s.session.count && (int32_t)(s.session.rounds->startMs - guestMs_) < 0) ++s.session.rounds, --s.session.count;
    if (keeper_.guest())
        for (gate::Slot& at : s.slots)
            for (const gate::Slot& of : own_) at.owners |= at.on && of.on && of.mhz == at.mhz;
    if (!keeper_.guest() && rest_.savesLaps()) {
        s.givesSaved = true;
        if (const laps::Place newest = rest_.newestSaved()) s.savedAt = (uint8_t)newest;
    }
    s.givesModes = !keeper_.guest() && rest_.savesModes();
    s.goesNear = s.goesNear && mayBeNear();
    if (havePage_) s.saved = &page_;
    rest_.guard(true);
    // A seat request waits until the scan has applied the changes queued
    // before it, a race request until its reply can go out, and a seat
    // change until it can be queued: not done yet, so the base sends it again.
    if (carried && (why != Refusal::None || station_.answers(q, s))) station_.done(q);
    if (carried && why != Refusal::None) station_.refuse(q, why);
    const size_t n = station_.reply(q, s, seq_++, reply, sizeof reply);
    rest_.guard(false);
    return n;
}
