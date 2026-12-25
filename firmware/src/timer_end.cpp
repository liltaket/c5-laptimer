#include "timer_end.h"

#include <stdio.h>
#include <string.h>

using gate::Refusal;

// What speaks against pairing now.
pairing::No TimerEnd::against() {
    if (device_.updateMode() || device_.onTrial()) return pairing::No::Trial;
    if (rest_.racing()) return pairing::No::Round;
    return rest_.dark() ? pairing::No::Dark : pairing::No::None;
}

void TimerEnd::follow(uint32_t nowMs) {
    if (serves() == serves_) return;
    serves_ = serves();
    lentSince_ = keeper_.lent();
    lentMs_ = nowMs;
    rest_.guard(true);
    station_.serve(lentSince_);
    rest_.guard(false);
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
    const pairing::Keeper::Got got = keeper_.open(air, n, out, &m, against(), device_.updateMode(), nowMs);
    follow(nowMs);   // that packet may have made a pair
    if (got == pairing::Keeper::Got::Send) {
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
    // While it is lent, a poll of its owner's: they take it back, and it is a
    // poll like any other then, or hear who has it.
    if (got == pairing::Keeper::Got::Call && !(polled && q.cmd == gate::kCmdTake && keeper_.takeBack())) {
        if (!polled) return h;
        h.poll = true;
        m = gate::encodeLent(q.net, station_.boot(), rest_.round(), keeper_.borrower(), seq_++, reply, sizeof reply);
        h.n = keeper_.close(reply, m, out, sizeof out);
        return h;
    }
    if (got == pairing::Keeper::Got::Call) {
        rest_.note("taken back by its owner");
        follow(nowMs);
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
    if (keeper_.lent() && ota && q.cmd != gate::kCmdOtaInfo && q.cmd != gate::kCmdOtaConfirm) {
        why = Refusal::Borrowed;
        return true;
    }
    // The laps and the power modes on its flash are its owner's, and so is their date.
    if (keeper_.lent() && (q.cmd == gate::kCmdGetSaved || q.cmd == gate::kCmdClearSaved || q.cmd == gate::kCmdTime || q.cmd == gate::kCmdGetModes)) {
        why = Refusal::Borrowed;
        return true;
    }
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
    case gate::kCmdNear:
        if (!goNear(q, nowMs)) why = Refusal::BadArgs;
        return true;
    case gate::kCmdMove: {
        uint32_t ms;
        rest_.guard(true);
        const bool waiting = station_.waiting();
        rest_.guard(false);
        if (keeper_.lent()) why = Refusal::Borrowed;
        else if (device_.onTrial()) why = Refusal::Updating;   // on everybody's channel
        else if (rest_.racing() || rest_.raceFrom(&ms)) why = Refusal::RoundOn;
        else if (waiting) why = Refusal::PassesWaiting;
        else if (q.argLen != 1 || !q.args[0] || q.args[0] >= pairing::kChannels) why = Refusal::BadArgs;
        else if (!keeper_.move(q.args[0])) why = Refusal::Failed;
        else near_ = false;
        return true;
    }
    case gate::kCmdTake: return true;   // done already, if there was anybody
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
    while (lentSince_ && s.session.count && (int32_t)(s.session.rounds->startMs - lentMs_) < 0) ++s.session.rounds, --s.session.count;
    if (!keeper_.lent() && rest_.savesLaps()) {
        s.givesSaved = true;
        if (const laps::Place newest = rest_.newestSaved()) s.savedAt = (uint8_t)newest;
    }
    s.givesModes = !keeper_.lent() && rest_.savesModes();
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
