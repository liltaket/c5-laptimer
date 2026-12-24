// The timer's real end of the link (firmware/src/gate_link.cpp) and a
// simulated air between it and the base station's (common/base_link.cpp), for
// the PC tests that need both.
#pragma once

#include <string>

#include "base_link.h"

// The timer as lora.cpp runs it: commands carried out, a reply per poll. A
// seat change reaches the seats a while later, when the scan applies it.
struct Timer {
    static constexpr uint32_t kApplyMs = 150;
    gate::Station station;
    gate::State state;
    int starts = 0, stops = 0, slotSets = 0, powerSets = 0, turnOffs = 0, savingSets = 0;
    hw::SavingSettings saving;
    uint16_t lastDelay = 0;
    gate::SetSlot lastSlot = {};
    uint32_t applyAtMs = 0;
    uint8_t heard = 0;   // polls for it, as lora.cpp counts them
    racelogic::Session session;   // the timer's own race, as race.cpp runs it
    uint8_t lapRF = 0;            // the base station's LapRF client's race, as told
    uint32_t lapRFFromMs = 0;
    int restarts = 0;
    bool knowsRestart = true, stuckSeats = false;
    bool older = false;           // answers as a timer from before the race session
    bool sendsAll = false;        // from before kCmdGetOlder
    detect::Detector detector;    // the timer's own pass finder, as timing.cpp runs it
    int detectReads = 0;
    int findReads = 0, heardReads = 0;
    explicit Timer(uint16_t boot) : station(gate::kDefaultNet, boot) {
        for (unsigned i = 0; i < gate::kSeats; ++i) state.slots[i] = {i == 0, (uint16_t)(5658 + 37 * i), 1000};
        state.seatsOn = 1;
        state.slotsCurrent = state.heard.works = true;
    }
    void tick() {
        if (state.slotsCurrent || state.nowMs < applyAtMs) return;
        if (!stuckSeats) state.slots[lastSlot.seat] = {lastSlot.on, lastSlot.mhz, lastSlot.threshold};
        state.slotsCurrent = true;
    }
    size_t answer(const uint8_t* data, size_t n, uint8_t* out) {
        lorapkt::Packet pkt;
        gate::Poll q;
        if (!lorapkt::decode(data, n, pkt) || !gate::decodePoll(pkt, q) || q.net != station.net()) return 0;
        state.pollsHeard = ++heard;
        if (sendsAll && !q.boot) q.ack = 0;
        state.pollSnrQ = 6;   // 1.5 dB
        bool racing = state.race != gate::kRaceStopped;
        const uint32_t raceFromMs = racing ? state.raceStartMs : lapRFFromMs;
        bool fresh = station.accept(q, racing || lapRF ? &raceFromMs : nullptr);
        gate::SetSlot s;
        // A seat while the one before is not applied: sent again.
        if (fresh && gate::setSlotArgs(q, s) && !state.slotsCurrent) fresh = false;
        if (fresh) {
            uint16_t d;
            if (gate::raceStartDelay(q, &d)) {
                ++starts, lastDelay = d, state.race = gate::kRaceRunning, state.raceStartMs = state.nowMs + d;
                uint8_t laps = gate::raceStartFinalLaps(q);
                if (!older && lapRF) station.refuse(q, gate::Refusal::LapRFRace);
                else if (!older && !session.start(state.nowMs, d, laps != 0, laps)) station.refuse(q, gate::Refusal::RoundOn);
            }
            racelogic::Format f;
            if (!older && gate::raceFormatArgs(q, f) && !session.setFormat(f)) station.refuse(q, gate::Refusal::RoundOn);
            if (!older && q.cmd == gate::kCmdRaceClear && !session.clear()) station.refuse(q, gate::Refusal::RoundOn);
            if (!older && q.cmd == gate::kCmdLapRFRace && q.argLen == 1) lapRF = q.args[0], lapRFFromMs = state.nowMs;
            uint32_t start;
            if (!older && gate::raceStopStart(q, &start) && session.anotherRound(start)) station.refuse(q, gate::Refusal::AnotherRound);
            else if (q.cmd == gate::kCmdRaceStop) ++stops, state.race = gate::kRaceStopped, session.stop(state.nowMs);
            if (q.cmd == gate::kCmdRestart && knowsRestart) ++restarts;
            else if (q.cmd == gate::kCmdRestart) station.refuse(q, gate::Refusal::Unknown);
            hw::PowerSettings ps;
            if (gate::powerArgs(q, ps)) ++powerSets, state.power.settings = ps;
            hw::SavingSettings v;
            if (gate::savingArgs(q, v)) ++savingSets, saving = v, state.saving = v;
            if (q.cmd == gate::kCmdPowerOff && state.power.source == hw::Source::Battery)
                ++turnOffs, state.power.turningOff = true;
            if (gate::setSlotArgs(q, s)) {
                ++slotSets;
                lastSlot = s;
                state.slotsCurrent = false;
                applyAtMs = state.nowMs + kApplyMs;
            }
        }
        detect::Change change;
        if (fresh && gate::detectChange(q, change)) detector.apply(change, (uint64_t)state.nowMs * 1000);
        detector.tick((uint64_t)state.nowMs * 1000);
        if (fresh && q.cmd == gate::kCmdFind) {
            const uint8_t n = state.find.n + (q.args[0] ? 1 : 0);
            state.find = find::View();
            state.find.n = n;
            if (q.args[0]) state.find.state = find::State::Searching, state.find.left = 60;
        }
        if (fresh && q.cmd == gate::kCmdListen && state.heard.on != (q.args[0] != 0)) state.heard.on = q.args[0], ++state.heard.changes;
        detect::SeatView views[gate::kSeats];
        for (unsigned i = 0; i < gate::kSeats; ++i) views[i] = detector.view(i);
        state.detectCurrent = !older;
        state.detect = gate::packDetect(detector.common(), views);
        if (fresh && station.answers(q, state)) {
            station.done(q);
            if (q.cmd == gate::kCmdGetDetect) ++detectReads;
            if (q.cmd == gate::kCmdGetFind) ++findReads;
            if (q.cmd == gate::kCmdGetHeard) ++heardReads;
        }
        state.pollRssi = -80;
        session.step(state.nowMs, 0, lapRF != 0);
        static racelogic::Round rounds[racelogic::kRounds];
        for (unsigned i = 0; i < session.roundCount(); ++i) rounds[i] = session.round(i);
        state.session.state = session.state();
        state.session.format = session.format();
        state.session.nextMs = session.nextMs();
        state.session.count = session.roundCount();
        state.session.rounds = rounds;
        state.session.changes = session.changes();
        state.session.id = session.id();
        size_t m = station.reply(q, state, 1, out, sx::kMaxPayload);
        if (!(older || sendsAll) || !m) return m;
        // A timer from before: its status ends before the race part (7 bytes),
        // the battery percent (1) and what came after (4), and it has no race replies.
        lorapkt::Packet r;
        lorapkt::decode(out, m, r);
        if (r.type == lorapkt::kTypeGateStatus) r.len = (uint8_t)(r.len - 2);   // before what the timer can
        if (older && r.type == lorapkt::kTypeGateRace) return 0;
        if (older && r.type == lorapkt::kTypeGateStatus) r.len = (uint8_t)(r.len - 12);
        return lorapkt::encode(r.type, r.seq, r.body, r.len, out, sx::kMaxPayload);
    }
};

constexpr air::Modulation kFast = {7, 812500};

struct Air {
    static constexpr uint32_t kTurnMs = 10;   // a poll's end to its reply's start: UARTs, the timer's work
    struct Packet {
        uint8_t data[sx::kMaxPayload];
        size_t n = 0;
        uint32_t start = 0, end = 0;
        bool on = false, lost = false;
    };
    base::Link link;
    Timer* timer;
    uint32_t now = 1000;
    uint32_t clockMs = 50000;   // the timer's clock runs on its own
    bool loseUp = false, loseDown = false;
    bool away = false;   // the base station's radio does something else: the link is not run at all
    unsigned loseUpEvery = 0, loseDownEvery = 0, polls = 0, replies = 0;   // every Nth poll or reply lost
    unsigned collisions = 0;
    unsigned loss = 0;   // percent of the packets each way, at random from rnd
    uint32_t rnd = 1;
    Packet poll, reply;
    // The protocol tests run at the fastest modulation, so their times stay
    // short; the tests of the link's timing run the one it uses.
    explicit Air(Timer* t, air::Modulation m = kFast) : timer(t) { link.setModulation(m); }
    uint32_t airMs(size_t n) const { return air::airtimeUs(link.modulation(), n) / 1000 + 1; }
    // Runs the link for ms milliseconds, a step per millisecond.
    void run(uint32_t ms) {
        for (uint32_t end = now + ms; now < end; ++now) {
            timer->state.nowMs = now + clockMs;
            timer->tick();
            if (poll.on && now >= poll.end) {
                poll.on = false;
                link.sendDone(true, now);
                if (!poll.lost && !loseUp && !lostRandomly() && !(loseUpEvery && ++polls % loseUpEvery == 0)) {
                    size_t m = timer->answer(poll.data, poll.n, reply.data);
                    if (m) {
                        reply.n = m;
                        reply.start = now + kTurnMs;
                        reply.end = reply.start + airMs(m);
                        reply.on = true;
                        reply.lost = false;
                    }
                }
            }
            if (reply.on && now >= reply.end) {
                reply.on = false;
                if (!away && !reply.lost && !lostDown()) link.received(reply.data, reply.n, -70, 9.5f, now);
            }
            if (!poll.on && !away) {
                size_t n = link.poll(now, poll.data, sizeof poll.data);
                if (n) {
                    poll.n = n;
                    poll.start = now;
                    poll.end = now + airMs(n);
                    poll.on = true;
                    // The timer is answering: neither hears the other.
                    poll.lost = reply.on;
                    if (reply.on) reply.lost = true, ++collisions;
                }
            }
        }
    }
    bool lostRandomly() {
        rnd ^= rnd << 13, rnd ^= rnd >> 17, rnd ^= rnd << 5;
        return loss && rnd % 100 < loss;
    }
    bool lostDown() { return loseDown || lostRandomly() || (loseDownEvery && ++replies % loseDownEvery == 0); }
    std::string api(const char* method, const char* path, const char* form, int* status = nullptr) {
        char out[16384];
        size_t len;
        int s = link.api(method, path, form, now, out, sizeof out, &len);
        if (status) *status = s;
        return std::string(out, len);
    }
};
