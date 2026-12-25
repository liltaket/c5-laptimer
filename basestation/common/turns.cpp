#include "turns.h"

namespace base {

uint32_t Turns::rnd() {   // splitmix32: any two seeds give different tosses
    uint32_t x = random_ += 0x9E3779B9u;
    x = (x ^ x >> 16) * 0x21F0AAADu;
    x = (x ^ x >> 15) * 0x735A2D97u;
    return x ^ x >> 15;
}

unsigned Turns::others(uint32_t nowMs) const {
    unsigned n = 0;
    for (const Place& p : ring_) n += !p.own && there(p, nowMs);
    return n;
}

unsigned Turns::places(uint32_t nowMs) const {
    unsigned n = 0;
    for (const Place& p : ring_) n += there(p, nowMs);
    n += unheard(nowMs);
    return n ? n - 1 : 0;
}

bool Turns::alone(uint32_t nowMs) const {
    for (const Place& p : ring_)
        if (about(p, nowMs)) return false;
    return !unheard(nowMs);
}

bool Turns::ownBeside(uint16_t net, uint32_t nowMs) const {
    for (const Place& p : ring_)
        if (p.own && p.net != net && there(p, nowMs)) return true;
    return false;
}

// Sets that a timer of its own hears, and this one does not.
unsigned Turns::unheard(uint32_t nowMs) const {
    unsigned told = 0, heard = 0;   // its own among them
    const auto known = [&](const Place& p) {
        return there(p, nowMs) || about(p, nowMs);
    };
    for (const Place& p : ring_) {
        if (!known(p)) continue;
        ++heard;
        if (p.own && p.told + 1u > told) told = p.told + 1u;
    }
    for (const Asked& a : asked_) {
        if (!a.net || a.khz != khz_ || nowMs - a.ms >= kLeftMs) continue;
        bool counted = false;
        for (const Place& p : ring_) counted |= p.net == a.net && known(p);
        heard += !counted;
    }
    return told > heard ? told - heard : 0;
}

void Turns::told(uint16_t net, unsigned hears) {
    for (Place& p : ring_)
        if (p.own && p.net == net && p.khz == khz_) p.told = (uint8_t)(hears > 255 ? 255 : hears);
}

void Turns::forget(uint16_t net) {
    for (Place& p : ring_) {
        if (net && p.net == net) p = Place();
    }
}

void Turns::tune(uint32_t khz, uint32_t nowMs) {
    if (khz == khz_) return;
    khz_ = khz;
    // What is left from longer ago says nothing any more, nor what a timer told then.
    for (Place& p : ring_) {
        if (!p.net || (p.khz == khz && nowMs - p.heardMs >= kKnownMs)) p = Place();
        else if (p.own && !there(p, nowMs)) p.told = 0;
    }
    ring_[0].used = true;
    have_ = company_ && nowMs - companyMs_ < kThereMs;
    sinceMs_ = nowMs;
    freeMs_ = nowMs + kSlotMs;
    extraMs_ = letGo_ = 0;
    lost_ = 0;
    anyLost_ = heardSince_ = onAir_ = false;
}

Turns::Place& Turns::place(uint16_t net, uint32_t nowMs) {
    Place* at = nullptr;
    for (Place& p : ring_) {
        if (p.used && p.net == net && p.khz == khz_) return p;
        if ((p.own && p.khz == khz_) || (p.used && !p.net)) continue;
        // A free one, or the one not heard for longest.
        if (!at || (at->used && (!p.used || nowMs - p.heardMs > nowMs - at->heardMs))) at = &p;
    }
    if (!at) at = &ring_[1];   // so many timers of its own there cannot be
    *at = Place();
    at->net = net;
    at->khz = khz_;
    at->used = true;
    return *at;
}

// net has its turn: those between the last one and it let theirs go by.
void Turns::polled(uint16_t net, bool own, uint32_t nowMs) {
    // Turns went by from the end of the last exchange, which everybody has
    // heard at the same moment. The guest's did only if there was room for one.
    const uint32_t from = (int32_t)(nowMs - freeMs_) > 0 ? freeMs_ : nowMs;
    const int32_t pause = have_ ? (int32_t)(nowMs - freeMs_) - (int32_t)(own ? 0 : kPollMs) + (int32_t)kLateMs : 0;
    int32_t guests = kGuestSlotMs;   // its turn is over so long after the last exchange
    for (const Place& p : ring_)
        if (p.net && in(p, nowMs) && steps(p.net) < steps(0)) guests += kSlotMs;
    for (Place& p : ring_) {
        if (!p.net) {
            if (pause >= guests && in(p, nowMs)) p.leftMs = from, p.heard = true;
            continue;
        }
        if (!have_ || p.net == net || steps(p.net) >= steps(net) || !in(p, nowMs)) continue;
        if (net == last_ && pause < (int32_t)kSlotMs) continue;   // again at once: nobody had a turn in between
        if (p.skipped < 255) ++p.skipped;
        p.leftMs = from;
    }
    Place& p = place(net, nowMs);
    p.own = own;
    // Its own first has one from an answer: else perhaps nobody has heard it.
    if (!own) p.again = there(p, nowMs), p.heard = true, p.heardMs = nowMs;
    p.skipped = 0;
    p.asked = false;
    if (!have_) sinceMs_ = nowMs;
    have_ = true;
    last_ = net;
}

void Turns::heard(uint16_t net, bool asks, uint32_t nowMs, bool hello) {
    if (!net) return;
    for (const Place& p : ring_)
        if (p.own && p.net == net) return;   // another link of this base station has it
    company_ = true;
    companyMs_ = nowMs;
    if (asks || !have_ || net != last_) polled(net, false, nowMs);
    Place& p = place(net, nowMs);
    if (asks) p.greeted = hello;
    else if (p.greeted) p.greeted = false, p.again = true, p.heardMs = nowMs;
    heardSince_ = true;
    freeMs_ = nowMs + (asks ? replyWaitMs_ : 0);
    extraMs_ = 0;
}

void Turns::sent(uint16_t net, uint32_t nowMs, bool hello) {
    polled(net, true, nowMs);
    Place& p = place(net, nowMs);
    if (hello) p.greeted = true;
    if (p.heard && !p.greeted) p.again = true, p.heardMs = nowMs;   // the others hear this one, answered or not
    Asked* at = &asked_[0];   // its own, or the one from longest ago
    for (Asked& a : asked_) {
        if (a.net == net && a.khz == khz_) {
            at = &a;
            break;
        }
        if (at->net && (!a.net || (int32_t)(a.ms - at->ms) < 0)) at = &a;
    }
    *at = {net, khz_, nowMs};
    heardSince_ = false;
    freeMs_ = nowMs;
    extraMs_ = 0;
    onAir_ = true;
}

void Turns::ended(uint16_t net, bool answered, uint32_t nowMs) {
    onAir_ = false;
    if (answered) {
        lost_ = 0;
        last_ = net;
        freeMs_ = nowMs;
        Place& p = place(net, nowMs);
        p.heard = p.again = true;
        p.greeted = false;
        p.heardMs = nowMs;
        const unsigned hidden = unheard(nowMs);
        extraMs_ = hidden ? hidden * kUnheardMs + rnd() % kJitterMs : 0;
        return;
    }
    Place& p = place(net, nowMs);
    // One that is off or gone while another of its own answers says nothing of
    // the channel.
    if (!there(p, nowMs) && ownBeside(net, nowMs)) {
        if (!heardSince_) last_ = net, freeMs_ = nowMs, extraMs_ = 0;
        return;
    }
    ++lost_;
    anyLost_ = true;
    lostMs_ = nowMs;
    letGo_ = rnd() % (lost_ < kTakes ? lost_ : kTakes);
    if (heardSince_) return;   // the others have gone on: their order holds
    last_ = net;
    freeMs_ = nowMs;
    const unsigned hidden = there(p, nowMs) ? unheard(nowMs) : 0;
    if (hidden) {
        // Out of range the first lost may be just that: the pace has kept clear
        // of the others so far.
        extraMs_ = lost_ == 1 ? hidden * kUnheardMs : rnd() % ((hidden + 1) * kUnheardMs);
        return;
    }
    // Where there is nobody two that ask in vain all the time would meet each
    // time. With others there the ring goes on, and a guest waits for its turn.
    extraMs_ = lost_ > 1 && !near_ && !others(nowMs) ? rnd() % kRandomMs : 0;
}

// Whether a turn of net's place begins now, since ms after the last exchange.
bool Turns::turnOf(uint16_t net, uint32_t since, uint32_t nowMs) const {
    uint32_t round = 0, before = 0;
    for (const Place& p : ring_) {
        if (!in(p, nowMs)) continue;
        const uint32_t slot = p.net ? kSlotMs : kGuestSlotMs;
        round += slot;
        if (!p.own && steps(p.net) < steps(net)) before += slot;
    }
    return since >= before && (since - before) % round < kLateMs;
}

bool Turns::mine(uint16_t net, uint32_t nowMs) {
    Place& me = place(net, nowMs);
    me.own = true;
    if (!wants(me, nowMs)) me.sinceMs = nowMs;
    me.asked = true;
    me.askedMs = nowMs;
    if (onAir_) return false;
    if (!have_) return true;
    if ((int32_t)(nowMs - freeMs_ - extraMs_) < 0) return false;
    const uint32_t since = nowMs - freeMs_ - extraMs_;

    // Its own that wait: the next in the ring, and the one outside it that
    // has waited for longest.
    bool alone = true, place = false;
    const Place *next = nullptr, *guest = nullptr;
    uint32_t round = 0;
    for (const Place& p : ring_) {
        const bool counts = in(p, nowMs);
        if (counts) round += kSlotMs;
        alone &= !counts || p.own || !p.net;
        place |= counts && p.own;
        if (!wants(p, nowMs)) continue;
        if (!next || steps(p.net) < steps(next->net)) next = &p;
        if (!counts && (!guest || nowMs - p.sinceMs > nowMs - guest->sinceMs)) guest = &p;
    }
    // Alone it asks on and on. A poll lost may have met somebody's hello: for
    // a while after it guests have their turns, but not before it has an
    // answer again, or a poor link would be poorer still.
    const bool met = anyLost_ && nowMs - lostMs_ < kMetMs;
    if (alone && (near_ || lost_ || !met || !in(ring_[0], nowMs) || since >= kGuestSlotMs)) return next == &me;
    if (place) {
        // Nobody heard since a poll in vain, though others have turns: perhaps
        // one of them begins at the same moment each time.
        uint32_t turnSince = since;
        if (lost_ && !heardSince_ && others(nowMs)) {
            if (tossMs_ != freeMs_) tossMs_ = freeMs_, laterMs_ = rnd() % 3 * kApartMs;
            if (since < laterMs_) return false;
            turnSince -= laterMs_;
        }
        // The first of its own places whose turn it is and that has a use for it.
        const Place* turn = nullptr;
        for (const Place& p : ring_)
            if (p.own && in(p, nowMs) && (wants(p, nowMs) || guest) && (!turn || steps(p.net) < steps(turn->net)) &&
                turnOf(p.net, turnSince, nowMs))
                turn = &p;
        if (!turn) return false;
        const bool lends = guest && (!wants(*turn, nowMs) || nowMs - guest->sinceMs >= kOwnWaitMs);
        return (lends ? guest : turn) == &me;
    }
    if (guest != &me) return false;
    // A guest's turn is known by the one before it. One that is alone offers
    // none (nor do older ones): then a turn is taken from it, which costs it a
    // packet, and makes it offer one as soon as it has an answer again.
    const Place& turn = ring_[0];
    const uint32_t quietMs = kNoOfferMs + others(nowMs) * kSlotMs;
    const bool taken = lost_ && nowMs - lostMs_ < kGuestMs;
    const bool offered = turn.heard && nowMs - turn.leftMs < quietMs;
    if (offered || taken ? in(turn, nowMs) && turnOf(0, since, nowMs) : nowMs - sinceMs_ >= quietMs && since < kLateMs) {
        // Two guests at once would meet each time: after the second lost one
        // each lets some turns go by.
        if (nowMs - triedMs_ > kLateMs) {
            try_ = offered || taken ? !letGo_ : rnd() % kTakes == 0;
            if (letGo_ && (offered || taken)) --letGo_;
        }
        triedMs_ = nowMs;
        if (try_) return true;
    }
    return since >= round + kSlotMs;
}

}  // namespace base
