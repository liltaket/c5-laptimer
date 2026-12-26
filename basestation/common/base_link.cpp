#include "base_link.h"

#include <string.h>

#include <algorithm>

#include "../../firmware/src/pairing.h"
#include "../../firmware/src/race_json.h"

namespace base {

void Link::setModem(const char* info) {
    size_t i = 0;
    for (; info[i] && i + 1 < sizeof modem_; ++i) {
        char c = info[i];
        modem_[i] = (c >= ' ' && c <= '~' && c != '"' && c != '\\') ? c : '?';
    }
    modem_[i] = 0;
}

void Link::setModulation(const air::Modulation& m) {
    mod_ = m;
    uint32_t maxAirMs = air::airtimeUs(m, gate::kLongestReply + (paired() ? seal::kTagBytes : 0)) / 1000 + 1;
    replyWaitMs_ = maxAirMs + kReplyTurnMs;
    turns().replyWait(replyWaitMs_);
    linkLostMs_ = 4 * (2 * maxAirMs + kReplyTurnMs) > kLinkLostMs ? 4 * (2 * maxAirMs + kReplyTurnMs) : kLinkLostMs;
}

void Link::pair(const seal::Pair& p, seal::Random random, uint32_t id) {
    seal_.pair(p, random);
    timerId_ = id;
    ++timerNo_;
    guest_ = Guest();
    taking_ = Take::No;
    forgetTimer();
    turns().forget(place_);
    place_ = p.net;
    setModulation(mod_);   // the replies are longer
}

// As a base station that has just started: it may be another timer. What
// waited for the one before is not for this one.
void Link::forgetTimer() {
    while (cmdCount_) giveUp(0);
    passesFromStart();
    forgetStart();
    boot_ = 0;
    race_ = gate::kRaceStopped;
    ota_ = ota::Info();
    otaBoot_ = 0;
    awaiting_ = false;
    turns().dropped(place_);
    silent_ = 0;
    forgetSaved();
    near_ = false;
    answered_ = Answered();
    meanDown_ = meanUp_ = Mean();
}

// All that is known of the timer's start before.
void Link::forgetStart() {
    olderIn();
    lastId_ = 0, haveIds_ = false;
    memset(done_, 0, sizeof done_);
    refusedSeen_ = 0;
    slotPages_ = slotsStale_ = 0;
    olderKept_ = givesOlder_ = olderRead_ = false;
    givesSaved_ = modes_.gives = modes_.changed = false;
    savedAnew();
    told_ = laps::Record();
    haveStatus_ = haveLevels_ = havePower_ = haveSaving_ = haveOffset_ = haveEmpty_ = haveHeard_ = haveUpSnr_ = haveBad_ = false;
    nearKnown_ = false;
    haveRace_ = haveFormat_ = needHeader_ = false;
    raceSum_ = syncedSum_ = fetchingSum_ = 0;
    pendRoundsCount_ = heldRounds_ = 0;
    pendHave_ = 0;
    detectSum_ = detectRead_ = detectPend_ = detectPages_ = 0;
    find_ = find::View();
    followFind_ = false;
    listens_ = listening_ = heardRead_ = false;
    heard_ = who::View();
    dirCount_ = dirNext_ = 0;
}

// How far its saved laps and power modes are read: again from the newest.
void Link::savedAnew() {
    savedRead_ = savedClearing_ = savedMissing_ = false;
    savedAsk_ = 0;
    modes_.read = modes_.missing = false;
    modes_.ask = 0;
}

// And which they are.
void Link::forgetSaved() {
    savedAnew();
    savedArea_ = 0;
    clearTo_ = 0;
    modes_.area = 0;
    modes_.seen = false;
}

// All of it but what is named here goes along, so that nothing new is left
// behind. In place: there is no room for a third one, neither on the stack nor
// always in memory.
void Link::change(Link& o) {
    if (&o == this) return;
    // One clock: what is known of one is not from after the other's last call.
    if (haveLatest_) o.latest(latestMs_);
    if (o.haveLatest_) latest(o.latestMs_);
    unsigned char* mine = reinterpret_cast<unsigned char*>(this);
    std::swap_ranges(mine, mine + sizeof *this, reinterpret_cast<unsigned char*>(&o));
    // The clock and the time of day, the radio and its board.
    std::swap(latestMs_, o.latestMs_), std::swap(upMs_, o.upMs_), std::swap(haveLatest_, o.haveLatest_), std::swap(wall_, o.wall_);
    std::swap(own_, o.own_), std::swap(shared_, o.shared_), std::swap(modem_, o.modem_);
    std::swap(noiseDbm_, o.noiseDbm_), std::swap(noisePeakDbm_, o.noisePeakDbm_), std::swap(noiseAtMs_, o.noiseAtMs_), std::swap(haveNoise_, o.haveNoise_);
    // What the one in use has to do that the others have not, and how often each is asked.
    std::swap(copy_, o.copy_), std::swap(modes_.copy, o.modes_.copy);
    std::swap(lapRFClient_, o.lapRFClient_), std::swap(lapRFRace_, o.lapRFRace_);
    std::swap(paused_, o.paused_), std::swap(quiet_, o.quiet_), std::swap(updating_, o.updating_), std::swap(seeking_, o.seeking_);
    std::swap(besideUp_, o.besideUp_), std::swap(besideBusy_, o.besideBusy_), std::swap(besideGapMs_, o.besideGapMs_), std::swap(besideTries_, o.besideTries_);
    // For each it is another timer.
    timerNo_ = o.timerNo_ = std::max(timerNo_, o.timerNo_) + 1;
    for (Link* l : {this, &o}) l->taking_ = Take::No, l->forgetSaved();
}

// What this one held is over: the timer's next rounds and passes are theirs.
void Link::heardGuest(const gate::Reply& r, uint32_t nowMs) {
    if (!guest_.on) {
        seatsWere_ = slotPages_ == kAllPages && !slotsStale_;
        for (unsigned i = 0; i < gate::kSeats; ++i) seatMhz_[i] = slots_[i].on ? slots_[i].mhz : 0;
        forgetTimer();
    }
    awaiting_ = resync_ = false;   // no command waits for it
    endMs_ = nowMs;
    turns().ended(place_, true, nowMs);
    silent_ = 0;
    guest_.on = true;
    guest_.round = r.race != gate::kRaceStopped;
    guest_.atMs = nowMs;
    memcpy(guest_.by, r.lentTo, sizeof guest_.by);
    guest_.other = r.lentMore && r.lentOff == gate::kLentOther;
    guest_.stays = r.lentMore;
    guest_.offKnown = r.lentMore && (seatsWere_ || !r.lentOff);
    guest_.offs = 0;
    for (unsigned i = 0; i < gate::kSeats && guest_.offKnown; ++i)
        if (r.lentOff >> i & 1 && seatMhz_[i]) guest_.off[guest_.offs++] = seatMhz_[i];
}

int Link::ownerSeats() const {
    if (!visits() || slotPages_ != kAllPages) return -1;
    int seats = 0;
    for (unsigned i = 0; i < gate::kSeats; ++i) seats |= slots_[i].owners << i;
    return seats;
}

void Link::unpair() {
    seal_.unpair();
    timerId_ = 0;
    ++timerNo_;
    guest_ = Guest();
    taking_ = Take::No;
    forgetTimer();
    turns().forget(place_);
    place_ = net_;
    resync_ = helloNow_ = false;
    setModulation(mod_);
}

static_assert(Turns::kLeftMs > gate::kNeighbourMs);

// Another set's packet, or noise.
void Link::hearOthers(const uint8_t* data, size_t n, uint32_t nowMs) {
    ++foreign_;
    lorapkt::Packet p;
    // Another base station looks for timers here, or is pairing with one:
    // they answer now, this one's own as well. A command goes first all the
    // same, and so do a round and an update.
    if (!raceHold() && !updating_ && lorapkt::decode(data, n, p) && p.type >= lorapkt::kTypePairFind && p.type <= lorapkt::kTypePairCancel) {
        if (p.type == lorapkt::kTypePairFind) quietMs_ = (p.body[0] < pairing::kAnswers ? p.body[0] : pairing::kAnswers) * pairing::kAnswerMs;
        else if (p.type == lorapkt::kTypePairStart || p.type == lorapkt::kTypePairOpen || p.type == lorapkt::kTypePairAdd) quietMs_ = replyWaitMs_;
        else return;
        quietFromMs_ = nowMs;
        return;
    }
    const uint16_t net = gate::netOnAir(data, n);
    if (!net || net == place_ || (!paired() && data[1] != seal::kVersion)) return;   // its own: said again by somebody
    const bool hello = data[2] == lorapkt::kTypeHello;
    turns().heard(net, hello || data[2] == lorapkt::kTypeGatePoll, nowMs, hello);
}

size_t Link::close(uint8_t* packet, size_t n, size_t cap) {
    if (!paired() || !n) return n;
    uint8_t sealed[sx::kMaxPayload];
    const size_t m = seal_.close(packet, n, sealed, sizeof sealed);
    if (m > cap) return 0;
    memcpy(packet, sealed, m);
    return m;
}

bool Link::open(const uint8_t* data, size_t n, uint8_t* out, size_t* m) {
    if (paired()) return seal_.open(data, n, out, m) == seal::Base::Got::Packet;
    if (n > sx::kMaxPayload) return false;
    memcpy(out, data, n);
    *m = n;
    return true;
}

void Link::countDirections(const gate::Reply& r) {
    if (!r.havePollLink) return;
    if (haveHeard_) {
        uint32_t sent = sent_ - sentAtStatus_, replies = replies_ - repliesAtStatus_;
        uint32_t heard = (uint8_t)(r.pollsHeard - lastHeard_);
        if (heard > sent) heard = sent;           // a poll the modem did not confirm
        if (replies > heard) replies = heard;
        dir_[dirNext_] = {(uint16_t)sent, (uint16_t)heard, (uint16_t)replies};
        dirNext_ = (dirNext_ + 1) % kDirSamples;
        if (dirCount_ < kDirSamples) ++dirCount_;
    }
    haveHeard_ = true;
    lastHeard_ = r.pollsHeard;
    sentAtStatus_ = sent_;
    repliesAtStatus_ = replies_;
    upSnr_ = r.pollSnrQ / 4.0f;
    meanUp_.add(upSnr_, 1 / 4.f);
    haveUpSnr_ = true;
}

void Link::countBad(const gate::Reply& r) {
    if (!r.haveBad) return;
    if (!haveBad_) badCrc_ = badHeader_ = 0;   // from here on: those before it are of no time that is known
    else badCrc_ += (uint8_t)(r.badCrc - lastBadCrc_), badHeader_ += (uint8_t)(r.badHeader - lastBadHeader_);
    haveBad_ = true;
    lastBadCrc_ = r.badCrc, lastBadHeader_ = r.badHeader;
}

void Link::lostPoll(uint32_t nowMs) {
    awaiting_ = false;
    endMs_ = nowMs;
    ++silent_;
    turns().ended(place_, false, nowMs);
    // Two that search at the same pace would meet each time, and one without
    // a pair somebody's search for timers.
    const unsigned places = turns().places(nowMs);
    const uint32_t spread = paired() ? kSearchGapMs / 4 : kSearchGapMs;
    searchMs_ = places ? kSearchGapMs + random() % (places * kSearchGapMs) : kSearchGapMs - spread / 2 + random() % spread;
    // It may have a guest, and then listens here for kCallMs at a time (keeper.h):
    // a poll is to begin in it. Two that call like that drift apart soon, as
    // a packet is shorter than the spread.
    if (paired() && !places && silent_ >= kAskInTurn) searchMs_ = kCallGapMs + random() % kCallSpreadMs;
    ++lost_;
    lossBits_ = (lossBits_ << 1) | 1;
    if (lossSeen_ < 32) ++lossSeen_;
}

bool Link::queued(uint8_t cmd) const {
    for (unsigned i = 0; i < cmdCount_; ++i)
        if (cmds_[i].cmd == cmd) return true;
    return false;
}

bool Link::raceAsked() const { return queued(gate::kCmdGetRace); }

bool Link::roundOn() const {
    bool on = race_ != gate::kRaceStopped || queued(gate::kCmdRaceStart) ||
              (haveFormat_ && (raceState_ == racelogic::State::Staging || raceState_ == racelogic::State::Running ||
                               raceState_ == racelogic::State::Finishing));
    return on && !queued(gate::kCmdRaceStop);
}

// Its place in failed_: the command's own number, a seat change's by seat.
unsigned Link::kindOf(uint8_t cmd, const uint8_t* args) {
    return cmd == gate::kCmdSetSlot && args[0] < gate::kSeats ? gate::kCmdLast + 1 + args[0] : cmd;
}

void Link::commandFailed(unsigned kind, gate::Refusal why) {
    uint32_t last = 0;
    for (const Failed& f : failed_) last = f.order > last ? f.order : last;
    failed_[kind].order = last + 1;
    failed_[kind].why = why;
    if (kind == gate::kCmdFind) findEnded(), followFind_ = false;
    if (kind == gate::kCmdClearSaved) clearTo_ = 0;
    ++cmdFailed_;
}

uint32_t Link::random() {   // xorshift32
    random_ ^= random_ << 13;
    random_ ^= random_ >> 17;
    random_ ^= random_ << 5;
    return random_;
}

// The next read of the session, one page at a time: its header when the
// status named a change, then its last rounds, which are what changes, then
// those not held as ended. A read given up (kCmdExpireMs) is asked again here.
void Link::followRace(uint32_t nowMs) {
    if (quiet_ || !haveRace_ || raceAsked()) return;
    uint8_t first;
    if (needHeader_) first = gate::kRaceHeader;
    else if (fetchingSum_ && nextRound() < pendRoundsCount_) first = (uint8_t)nextRound();
    else return;
    command(gate::kCmdGetRace, &first, 1, nowMs);
}

unsigned Link::nextRound() const {
    if (!pendRoundsCount_) return 0;
    if (!(pendHave_ >> (pendRoundsCount_ - 1) & 1)) return raceTail();
    unsigned i = 0;
    while (i < pendRoundsCount_ && (pendHave_ >> i & 1)) ++i;
    return i;
}

void Link::storeRace(const gate::Reply& r) {
    if (r.first == gate::kRaceHeader) {
        needHeader_ = false;
        pendSession_ = r.session;
        pendState_ = r.raceState;
        pendFormat_ = r.format;
        pendNextMs_ = r.nextMs;
        pendRoundsCount_ = r.roundCount;
        pendHave_ = 0;
    } else {
        if (needHeader_ || !pendRoundsCount_ || r.first != nextRound()) return;   // not the page asked for last: asked again
        unsigned last = pendRoundsCount_ - 1;
        bool tail = !(pendHave_ >> last & 1);
        // The rounds are numbered in a row. A page that does not fit the ones
        // read, or ends short of the last round, is of a session that has
        // changed since its header.
        for (unsigned k = 0; k < r.count; ++k) {
            unsigned i = r.first + k;
            if (i > last || (!tail && r.rounds[k].n != (uint16_t)(pendRounds_[last].n - (last - i)))) {
                needHeader_ = true;
                return;
            }
            pendRounds_[i] = r.rounds[k];
            pendHave_ |= 1u << i;
        }
        if (!r.count || (tail && !(pendHave_ >> last & 1))) {
            needHeader_ = true;
            return;
        }
        // An ended round of the same session never changes, only its place:
        // the oldest goes when a new one needs room.
        if (tail && haveFormat_ && pendSession_ == session_)
            for (unsigned k = 0; k < heldRounds_; ++k) {
                uint16_t back = (uint16_t)(pendRounds_[last].n - rounds_[k].n);
                if (back > last || !rounds_[k].endMs || (pendHave_ >> (last - back) & 1)) continue;
                pendRounds_[last - back] = rounds_[k];
                pendHave_ |= 1u << (last - back);
            }
    }
    // Publish the header and its rounds together so /api/state never pairs a
    // new round's state with an empty or older round list.
    if (!needHeader_ && nextRound() >= pendRoundsCount_) {
        haveFormat_ = true;
        session_ = pendSession_;
        raceState_ = pendState_;
        format_ = pendFormat_;
        nextMs_ = pendNextMs_;
        heldRounds_ = pendRoundsCount_;
        for (unsigned i = 0; i < heldRounds_; ++i) rounds_[i] = pendRounds_[i];
        syncedSum_ = fetchingSum_;
        fetchingSum_ = 0;
    }
}

// The next read of the pass detection, one page at a time.
void Link::followDetect(uint32_t nowMs) {
    if (quiet_ || !detectSum_ || detectSum_ == detectRead_ || queued(gate::kCmdGetDetect)) return;
    for (uint8_t page = 0; page < gate::kSeats; page += gate::kSlotsPerReply)
        if (detectSum_ != detectPend_ || !(detectPages_ & (1u << (page / gate::kSlotsPerReply)))) {
            command(gate::kCmdGetDetect, &page, 1, nowMs);
            return;
        }
}

void Link::storeDetect(const gate::Reply& r) {
    if (r.detectSum != detectPend_) detectPend_ = r.detectSum, detectPages_ = 0;
    pending_.linked = r.detect.linked;
    pending_.mode = r.detect.mode;
    pending_.adapt = r.detect.adapt;
    pending_.sens = r.detect.sens;
    pending_.drop = r.detect.drop;
    for (unsigned k = 0; k < gate::kSlotsPerReply; ++k) pending_.seats[r.first + k] = r.detect.seats[r.first + k];
    detectPages_ |= (uint8_t)(1u << (r.first / gate::kSlotsPerReply));
    // It changed after the status that asked for it. The next one says how it
    // stands, and what is left is read then: a read right away would take that
    // status's place, again and again while it changes.
    if (r.detectSum != detectSum_) detectSum_ = 0;
    if (detectPages_ != kAllPages) return;
    detect_ = pending_;
    detectRead_ = detectPend_;
}

// n stays: the page waits for a new one, which only the timer gives.
void Link::findEnded() {
    const uint8_t n = find_.n;
    find_ = find::View();
    find_.n = n;
}

void Link::followFind(uint32_t nowMs) {
    if (quiet_ || !followFind_ || queued(gate::kCmdFind) || queued(gate::kCmdGetFind) ||
        nowMs - findReadMs_ < kFindReadMs)
        return;
    findReadMs_ = nowMs;
    command(gate::kCmdGetFind, nullptr, 0, nowMs);
}

void Link::followHeard(uint32_t nowMs) {
    if (quiet_ || !listening_ || queued(gate::kCmdGetHeard) || (heardRead_ && nowMs - heardReadMs_ < kHeardReadMs)) return;
    command(gate::kCmdGetHeard, nullptr, 0, nowMs);
}

// The refusal in a status: of one of this base station's commands, by its
// number, if it is not the one already seen.
void Link::noteRefusal(const gate::Reply& r) {
    if (!r.haveRefused || r.refusedSeq == refusedSeen_) return;
    refusedSeen_ = r.refusedSeq;
    for (const Done& d : done_)
        if (d.seq == r.refusedSeq && d.kind) commandFailed(d.kind, r.refused);
}

bool Link::slotsAsked() const {
    for (unsigned i = 0; i < cmdCount_; ++i)
        if (cmds_[i].cmd == gate::kCmdGetSlots || cmds_[i].cmd == gate::kCmdSetSlot) return true;
    return false;
}

void Link::popCommand(unsigned i) {
    for (++i; i < cmdCount_; ++i) cmds_[i - 1] = cmds_[i];
    --cmdCount_;
}

void Link::tellFailed(Cmd& c) {
    if (c.page && !c.told) commandFailed(kindOf(c.cmd, c.args), gate::Refusal::None);
    c.told = true;
}

void Link::giveUp(unsigned i) {
    if (cmds_[i].cmd == gate::kCmdNear) nearKnown_ = false;
    if (cmds_[i].cmd == gate::kCmdTime) told_ = laps::Record();
    tellFailed(cmds_[i]);
    popCommand(i);
}

// The next poll as soon as the last is answered or given up; slower while
// idle (a command still at once), and while no timer answers. Beside others a
// lost poll is most often one that met theirs. One that is silent beside
// another timer of this base station is asked seldom, also if it has a guest.
uint32_t Link::gap(uint32_t nowMs) const {
    const bool aside = silent_ >= besideTries_ && (besideUp_ || turns().ownBeside(place_, nowMs));
    if (calls() || ((resync_ || helloNow_) && !aside)) return kPollGapMs;
    if (guest_.on) return !silent_ ? kGuestGapMs : aside ? kBesideGapMs : kSeekGapMs;
    const unsigned others = turns().others(nowMs);
    if (others && silent_ && silent_ < kAskInTurn && !aside) return kPollGapMs;
    if (!linkUp(nowMs)) return seeking_ ? kSeekGapMs : aside ? others && besideGapMs_ < kBesideSetsMs ? kBesideSetsMs : besideGapMs_ : searchMs_;
    return busy(nowMs) || cmdCount_ ? kPollGapMs : kIdleGapMs + others * kCrowdMs;
}

size_t Link::poll(uint32_t nowMs, uint8_t* out, size_t cap) {
    nowMs = latest(nowMs);
    if (paused_) {
        awaiting_ = false;
        turns().dropped(place_);
        return 0;
    }
    if (awaiting_) {
        // The reply's wait counts from the end of the poll, or twice as long
        // from its start if the modem has not said (a poll is never longer
        // than the longest reply).
        uint32_t since = nowMs - (sentDone_ ? sentDoneMs_ : sentMs_);
        if (since < (sentDone_ ? replyWaitMs_ : 2 * replyWaitMs_)) return 0;
        lostPoll(nowMs);
    }
    // A command the timer has not confirmed in time is given up: carried
    // out late, a race start would be worse than not at all. One that was
    // sent may have been carried out, its answer lost: it is not sent again,
    // and the next reply tells. The page is told that it failed if none
    // comes for kDoubtMs, and that is taken back if it had not.
    for (unsigned i = 0; i < cmdCount_;) {
        const uint32_t age = nowMs - cmds_[i].queuedMs;
        const bool over = age > cmds_[i].lifeMs;
        if (over && !cmds_[i].seq) {
            giveUp(i);
            continue;
        }
        if (over && age - cmds_[i].lifeMs > kDoubtMs) tellFailed(cmds_[i]);
        ++i;
    }

    if (hushed_ || !due(nowMs)) return 0;
    if (quietMs_ && nowMs - quietFromMs_ >= quietMs_) quietMs_ = 0;
    if (quietMs_ && !cmdCount_) return 0;
    if (!turns().mine(place_, nowMs)) return 0;

    auto sent = [&](size_t n, bool hello = false) {
        awaiting_ = true;
        due_ = false;
        sentDone_ = false;
        sending_ = true;
        if (polls_) cycleMs_ = nowMs - sentMs_;
        sentMs_ = nowMs;
        sentKhz_ = taking_ != Take::No ? 0 : turns().khz();   // it answers from where the guest is, whatever is pressed meanwhile
        ++polls_;
        turns().sent(place_, nowMs, hello);
        helloNow_ = false;
        return n;
    };
    if (paired() && (seal_.needsHello() || silent_ >= kSilentPolls))
        return sent(seal_.hello(out, cap), true);

    if (olderDue(nowMs)) passesFromStart();
    gate::Poll p;
    p.net = net_;
    p.boot = fromStart_ ? 0 : boot_;
    p.ack = p.boot ? lastId_ : gate::kNewestFirst;
    // Commands wait for the first reply: it tells which sequence numbers the
    // timer has already used. Taking it back needs none: it is asked for
    // until a reply comes.
    if (taking_ != Take::No) {
        p.cmd = gate::kCmdTake;
        if (taking_ == Take::AfterRound) p.argLen = 1, p.args[0] = 1;
    } else if (cmdCount_ && boot_ && !resync_) {
        Cmd& c = cmds_[0];
        if (!c.seq) c.seq = takeSeq();
        if (nowMs - c.queuedMs <= c.lifeMs) {
            p.cmdSeq = c.seq;
            p.cmd = c.cmd;
            p.argLen = c.argLen;
            memcpy(p.args, c.args, c.argLen);
        }
    }
    else if (const bool laps = savedDue(nowMs); laps || modesDue(nowMs)) {
        const laps::Place ask = laps ? savedAsk_ : modes_.ask;
        p.cmdSeq = takeSeq();
        p.cmd = laps ? gate::kCmdGetSaved : gate::kCmdGetModes;
        p.argLen = 4;
        for (unsigned i = 0; i < 4; ++i) p.args[i] = (uint8_t)(ask >> 8 * i);
    }
    size_t n = close(out, gate::encodePoll(p, seq_, out, cap), cap);
    if (!n) return 0;
    ++seq_;
    return sent(n);
}

// Not the number the timer names in its last refusal, which would be taken
// for this one's, or this one's for that.
uint8_t Link::takeSeq() {
    if (nextSeq_ == refusedSeen_) nextSeq_ = nextSeq_ == 255 ? 1 : nextSeq_ + 1;
    const uint8_t seq = nextSeq_;
    nextSeq_ = nextSeq_ == 255 ? 1 : nextSeq_ + 1;
    return seq;
}

// A clear somebody waits for, or passes without their channel: at the pace there is.
bool Link::savedDue(uint32_t nowMs) const {
    if (!copy_ || !copy_->works() || !givesSaved_ || !linkUp(nowMs) || resync_ || taking_ != Take::No || fromStart_ || quiet_ || updating_ || raceHold() ||
        olderComing() || (clearTo_ || noChannel_ ? havePassMs_ && nowMs - lastPassMs_ < kOlderAfterMs : busy(nowMs)))
        return false;
    const bool whole = savedRead_ && !savedNew_ && !savedClearing_ && !savedMissing_ && !clearTo_;
    return !whole && (!savedRead_ || savedNew_ || nowMs - savedMs_ >= (clearTo_ ? kPollGapMs : kSavedAgainMs));
}

void Link::storeSaved(const gate::Reply& r, uint32_t nowMs) {
    if (!copy_) return;
    if (savedArea_ && r.saved.area != savedArea_) {
        // The timer has begun anew. A place of the area before says nothing in
        // this one: they are read from the newest.
        const bool older = savedAsk_;
        savedArea_ = r.saved.area;
        clearTo_ = 0;
        savedAsk_ = 0;
        savedRead_ = false;
        if (older) return;
    }
    if (r.saved.before != savedAsk_) return;   // to an earlier question
    if (!savedAsk_) savedNew_ = savedRead_ = false;
    savedArea_ = r.saved.area;
    savedClearing_ = r.saved.clearing;
    const LapCopy::Next next = copy_->add(r.saved, timerId_);
    savedMissing_ = r.saved.missing || next.failed || next.full;
    savedAsk_ = next.ask ? next.before : 0;
    savedRead_ = !next.ask;
    savedMs_ = nowMs;
    if (savedRead_ && noChannel_) findChannels();
    if (clearTo_ && copy_->forgotten(savedArea_) >= clearTo_) clearTo_ = 0;
    // It took the command, and has started again before that was on its flash.
    if (clearTo_ && savedRead_ && !next.failed && !savedClearing_ && !cmdCount_) sendClear(clearTo_, nowMs);
}

// 0 while a change to the seat is not read back, too.
uint16_t Link::mhzAt(unsigned seat, uint32_t timerMs) const {
    return slotPages_ == kAllPages && seat < gate::kSeats && seatRead(seat) && (int32_t)(timerMs - tunedMs_[seat]) >= 0 ? slots_[seat].mhz : 0;
}

// Another channel was read. It was changed after it was last sure to be the
// old one: what was flown since was on either.
void Link::retuned(unsigned seat, uint32_t timerMs) {
    bool any = false;
    for (uint32_t n = nextN_ - 1; const StoredPass* s = pass(n); --n) {
        if (s->boot != boot_) break;
        // A pass can be told after later ones: the timer may hold one back.
        if (s->seat != seat || !s->mhz || (int32_t)(s->ms - tunedToMs_[seat]) <= 0) continue;
        place(n).mhz = 0;
        place(n).either = true;
        any = true;
    }
    if (any) lacksChannel(), ++channelsFound_;
    tunedMs_[seat] = timerMs;
}

void Link::findChannels() {
    struct Look {
        Link& link;
        uint16_t back = 0;   // how far before the last id the oldest one held is
        bool found = false;
    } look = {*this};
    for (uint32_t n = nextN_ - 1; const StoredPass* s = pass(n); --n) {
        if (s->boot != boot_) break;
        look.back = (uint16_t)(lastId_ - s->id);
    }
    copy_->all(savedArea_, [](void* me, laps::Place, const laps::Record& r) {
        Look& s = *(Look*)me;
        const uint16_t mhz = r.kind == laps::Kind::Pass && r.start == s.link.boot_ ? laps::mhzOf(r) : 0;
        if (!mhz || (uint16_t)(s.link.lastId_ - r.number) > s.back) return;
        for (uint32_t n = s.link.nextN_ - 1; const StoredPass* p = s.link.pass(n); --n) {
            if (p->boot != r.start) break;
            if (p->id != r.number || p->ms != r.ms || p->seat != r.low) continue;
            s.found |= p->mhz != mhz;
            s.link.place(n).mhz = mhz;
            s.link.place(n).either = false;
            break;
        }
    }, &look);
    if (look.found) ++channelsFound_;
    noChannel_ = false;
    for (uint32_t n = nextN_ - 1; const StoredPass* s = pass(n); --n) noChannel_ |= !s->mhz && s->boot == boot_;
}

bool Link::sendClear(laps::Place to, uint32_t nowMs) {
    uint8_t a[gate::kClearSavedArgs];
    gate::clearSavedArgs(savedArea_, to, a);
    return command(gate::kCmdClearSaved, a, sizeof a, nowMs, true);
}

// Only at the idle pace, and never while a round runs or is staged.
bool Link::modesDue(uint32_t nowMs) const {
    if (!modes_.copy || !modes_.copy->works() || !modes_.gives || !linkUp(nowMs) || resync_ || taking_ != Take::No || fromStart_ || quiet_ || updating_ ||
        raceHold() || olderComing() || busy(nowMs))
        return false;
    return !modes_.read || modes_.changed || nowMs - modes_.ms >= kModesAgainMs;
}

void Link::storeModes(const gate::Reply& r, uint32_t nowMs) {
    if (!modes_.copy) return;
    if (modes_.area && r.saved.area != modes_.area) {   // begun anew, as in storeSaved()
        const bool older = modes_.ask;
        modes_.ask = 0;
        modes_.read = modes_.seen = false;
        modes_.area = r.saved.area;
        if (older) return;
    }
    if (r.saved.before != modes_.ask) return;   // to an earlier question
    modes_.area = r.saved.area;
    const LapCopy::Next next = modes_.copy->add(r.saved, timerId_);
    modes_.missing = r.saved.missing || next.failed || next.full;
    if (!modes_.ask && modes_.copy->newest(modes_.area) == r.saved.first) {
        modes_.changed = false;
        // There was nothing newer up to now, if the timer's clock is known.
        modes_.seen = haveStatus_ && !r.saved.missing;
        modes_.seenBoot = boot_;
        modes_.seenMs = timerMs_ + (nowMs - timerAtMs_);
    }
    modes_.ask = next.ask ? next.before : 0;
    modes_.read = !next.ask;
    modes_.ms = nowMs;
}

// A timer with neither GPS nor a time server learns the time here, for the
// date of the laps on its flash: once in each of its starts, and again if it
// was another.
void Link::followTime(uint32_t nowMs) {
    int64_t utc;
    laps::Record date;
    if ((!givesSaved_ && !modes_.gives) || !haveStatus_ || knowsTime_ || quiet_ || updating_ || cmdCount_ || raceHold() || !wall_.utc(upMs_, &utc)) return;
    if (!laps::dateRecord(boot_, timerMs_ + (nowMs - timerAtMs_), utc, (uint8_t)wall_.from(), &date)) return;
    if (told_.kind == laps::Kind::Date && laps::apart(told_, date) <= laps::kDateMovedMs) return;
    uint8_t args[gate::kTimeArgs];
    gate::timeArgs(date, args);
    if (command(gate::kCmdTime, args, sizeof args, nowMs)) told_ = date;
}

bool Link::savedClearing() const { return clearTo_ || savedClearing_ || (copy_ && copy_->forgetting()); }

bool Link::olderDue(uint32_t nowMs) const {
    return olderKept_ && !olderComing() && !fromStart_ && !quiet_ && !updating_ && !raceHold() && linkUp(nowMs) &&
           nowMs - bootAtMs_ >= kOlderAfterMs && (!havePassMs_ || nowMs - lastPassMs_ >= kOlderAfterMs);
}

void Link::passesFromStart() {
    olderKept_ = olderRead_ = passesFrom1_ = false;
    fromStart_ = true;
    lastId_ = 0, haveIds_ = false;
    nextN_ = 1;
    shift_ = older_ = 0;
    run_ = random();
}

const char* Link::raceHold() const {
    if (race_ != gate::kRaceStopped) return "a race is running";
    if (lapRFRace_) return "LiveTime runs a race: stop it first";
    if (haveFormat_ && raceState_ == racelogic::State::Waiting)
        return "auto-start is counting down to the next round: stop it first";
    return nullptr;
}

bool Link::flown(uint32_t nowMs) const {
    return race_ != gate::kRaceStopped || lapRFRace_ || (haveFormat_ && raceState_ != racelogic::State::Idle) ||
           waiting_ || (havePassMs_ && nowMs - lastPassMs_ < kBusyAfterPassMs);
}

bool Link::busyItself(uint32_t nowMs) const {
    return flown(nowMs) || cmdCount_ || (haveCmdMs_ && nowMs - lastCmdMs_ < kBusyAfterCmdMs);
}

void Link::storePasses(const gate::Reply& r) {
    for (unsigned i = 0; i < r.count; ++i) {
        const uint16_t ahead = (uint16_t)(r.passes[i].id - lastId_);
        // Already held: the timer keeps only so many to send again. Any other
        // number is a new one, however many it made while we were away.
        if (haveIds_ && (uint16_t)-ahead < gate::Station::kKept) continue;
        // A reply starts at the oldest pass not confirmed, so a gap in it is
        // passes the timer dropped while we were away. Not before the first
        // pass from a timer that ran before this base station started: an
        // earlier start of it may have got those.
        if (ahead > 1 && (haveIds_ || passesFrom1_)) ++gaps_, lostPasses_ += ahead - 1u;
        store(r.passes[i]);
        lastId_ = r.passes[i].id;
        if (!haveIds_) firstId_ = lastId_, haveIds_ = true;
        lastPassMs_ = latestMs_;
        havePassMs_ = true;
    }
}

void Link::store(const gate::Pass& p) {
    StoredPass& s = place(nextN_) = {boot_, p};
    s.mhz = mhzAt(p.seat, p.ms);
    if (!s.mhz) lacksChannel();
    ++nextN_;
}

void Link::followOlder(uint32_t nowMs) {
    if (!olderComing() || quiet_ || fromStart_ || cmdCount_ || !haveIds_) return;
    const uint8_t before[] = {(uint8_t)firstId_, (uint8_t)(firstId_ >> 8)};
    command(gate::kCmdGetOlder, before, sizeof before, nowMs);
}

// Older ones go in front of number 1, the newest of them next to it.
void Link::storeOlder(const gate::Reply& r) {
    if (!olderComing()) return;
    bool room = true;
    for (unsigned i = r.count; i--;) {
        if (r.passes[i].id != (uint16_t)(firstId_ - 1)) return;   // to an earlier question
        room = nextN_ + older_ <= kPasses;
        if (!room) break;
        place(0u - older_++) = {boot_, r.passes[i]};   // without its channel
        lacksChannel();
        firstId_ = r.passes[i].id;
    }
    if (room && r.count == gate::kPassesPerReply) return;
    olderRead_ = true;
    olderKept_ = false;
    olderIn();
}

// Numbers them all from the oldest. Whoever reads the passes starts again.
void Link::olderIn() {
    if (!older_) return;
    shift_ += older_;
    nextN_ += older_;
    older_ = 0;
    run_ = random();
}

const StoredPass* Link::pass(uint32_t n) const {
    if (!n || n >= nextN_ || nextN_ - n > kPasses) return nullptr;
    return &passes_[(n - shift_) % kPasses];
}

void Link::received(const uint8_t* data, size_t n, int rssi, float snr, uint32_t nowMs) {
    nowMs = latest(nowMs);
    const uint32_t saidMs = nowMs - air::airtimeUs(mod_, n) / 1000;   // it began then
    uint8_t plain[sx::kMaxPayload];
    size_t m;
    if (paired()) {
        const seal::Base::Got got = seal_.open(data, n, plain, &m);
        if (got == seal::Base::Got::Session) {   // the timer answered the hello
            awaiting_ = false;
            endMs_ = nowMs;
            turns().ended(place_, true, nowMs);
            silent_ = 0;
            // It may have started again without a word of it: a command that
            // it has carried out since would get a new number then, and be
            // carried out twice.
            resync_ = true;
            return;
        }
        if (got == seal::Base::Got::Ask) {   // it started again: a hello now
            awaiting_ = false;
            endMs_ = nowMs;
            turns().ended(place_, true, nowMs);
            silent_ = 0;
            helloNow_ = true;
            return;
        }
        if (got != seal::Base::Got::Packet) return hearOthers(data, n, nowMs);
        data = plain, n = m;
    }
    lorapkt::Packet pkt;
    gate::Reply r;
    if (!lorapkt::decode(data, n, pkt) || !gate::decodeReply(pkt, r) || r.net != net_)
        return hearOthers(data, n, nowMs);
    if (r.type == lorapkt::kTypeGateLent) return heardGuest(r, nowMs);
    // The first one after a guest still comes from where that one is.
    if (awaiting_ && !guest_.on) answered_ = {sentKhz_, sentMs_};
    guest_ = Guest();
    taking_ = Take::No;
    silent_ = 0;
    besideTries_ = kBesideTries;
    turns().ended(place_, true, nowMs);
    if (awaiting_) {
        lossBits_ <<= 1;
        if (lossSeen_ < 32) ++lossSeen_;
    }
    awaiting_ = false;
    fromStart_ = false;
    ++replies_;
    lastReplyIdle_ = !busy(nowMs);   // the pace this poll went out at
    // savedAt_ comes round to the same after 255 records, which takes longer.
    savedNew_ |= nowMs - lastReplyMs_ >= kSavedAgainMs;
    lastReplyMs_ = endMs_ = nowMs;
    rttMs_ = nowMs - sentMs_;
    if (rttMs_ > rttMaxMs_) rttMaxMs_ = rttMs_;
    rssi_ = rssi;
    snr_ = snr;
    meanDown_.add(snr, 1 / 8.f);

    if (r.boot != boot_) {
        // A timer start (or the first reply): its passes count from 1, and
        // its last command number tells where ours go on. A start with a last
        // moment on the old clock is not for this one.
        passesFrom1_ = boot_ != 0;
        bootBefore_ = haveOffset_ ? boot_ : 0;
        offsetBefore_ = offset_;
        boot_ = r.boot;
        bootAtMs_ = nowMs;
        forgetStart();
        nextSeq_ = r.cmdAck == 255 ? 1 : r.cmdAck + 1;
        unsigned kept = 0;
        for (unsigned i = 0; i < cmdCount_; ++i) {
            if (passesFrom1_ && cmds_[i].cmd == gate::kCmdRestart) continue;   // it has: not again
            if (cmds_[i].thisBoot) {
                tellFailed(cmds_[i]);
                continue;
            }
            cmds_[kept] = cmds_[i];
            cmds_[kept++].seq = 0;
        }
        cmdCount_ = kept;
        if (!quiet_) {
            uint8_t page = 0;
            command(gate::kCmdGetSlots, &page, 1, nowMs);
            page = gate::kSlotsPerReply;
            command(gate::kCmdGetSlots, &page, 1, nowMs);
        }
    }
    race_ = r.race;
    if (resync_) {
        // Another base station may have had the timer meanwhile: a command
        // it has not confirmed gets a number it has not seen.
        resync_ = false;
        nextSeq_ = r.cmdAck == 255 ? 1 : r.cmdAck + 1;
        if (cmdCount_ && cmds_[0].seq != r.cmdAck) cmds_[0].seq = 0;
    }
    if (cmdCount_ && cmds_[0].seq && r.cmdAck != cmds_[0].seq && nowMs - cmds_[0].queuedMs > cmds_[0].lifeMs)
        giveUp(0);   // it was not carried out, nor will be
    if (cmdCount_ && cmds_[0].seq && r.cmdAck == cmds_[0].seq) {
        Cmd done = cmds_[0];
        popCommand();
        unsigned kind = done.page ? kindOf(done.cmd, done.args) : 0;
        if (kind) {
            failed_[kind] = Failed();   // a refusal comes in the status after it
            cmdLate_ += done.told;
        }
        nearKnown_ |= done.cmd == gate::kCmdNear;
        done_[doneNext_] = {done.seq, (uint8_t)kind};
        doneNext_ = (doneNext_ + 1) % kDone;
        if (done.cmd == gate::kCmdSetSlot) {   // read the seats back, once after the last change waiting
            if (done.args[0] < gate::kSeats) {
                ++seatSets_[done.args[0]];
                slotsStale_ |= (uint8_t)(1u << (done.args[0] / gate::kSlotsPerReply));
            }
            uint8_t page = (uint8_t)(done.args[0] / gate::kSlotsPerReply * gate::kSlotsPerReply);
            bool later = false;
            for (unsigned i = 0; i < cmdCount_; ++i)
                later |= (cmds_[i].cmd == gate::kCmdSetSlot && cmds_[i].args[0] / gate::kSlotsPerReply * gate::kSlotsPerReply == page) ||
                         (cmds_[i].cmd == gate::kCmdGetSlots && cmds_[i].args[0] == page);
            if (!later) command(gate::kCmdGetSlots, &page, 1, nowMs);
        }
        // A round the timer no longer holds: the session changed meanwhile.
        if (done.cmd == gate::kCmdGetRace && r.type != lorapkt::kTypeGateRace) needHeader_ = true;
    }
    switch (r.type) {
    case lorapkt::kTypeGateStatus:
        timerMs_ = r.nowMs;
        timerAtMs_ = nowMs;
        if (!haveOffset_ || (int32_t)(saidMs - r.nowMs - offset_) < 0) {
            offset_ = saidMs - r.nowMs;
            offsetAtMs_ = nowMs;
            haveOffset_ = true;
        } else if (nowMs - offsetAtMs_ >= kOffsetCreepMs) {
            ++offset_;
            offsetAtMs_ = nowMs;
        }
        raceStartMs_ = r.raceStartMs;
        raceTold_ = r.race;
        seatsOn_ = r.seatsOn;
        upRssi_ = r.pollRssi;
        countDirections(r);
        countBad(r);
        waiting_ = r.waiting;
        noteRefusal(r);
        receiverStopped_ = r.receiverStopped;
        // Another power mode: the timer has written it down, or is about to.
        if (haveStatus_ && (resting_.value != r.resting || power_.source != r.power.source || power_.turningOff != r.power.turningOff)) modes_.changed = true;
        resting_ = hw::Opt<bool>();
        if (r.haveRefused) resting_.set(r.resting);
        givesOlder_ = r.givesOlder;
        givesSaved_ = r.givesSaved;
        modes_.gives = r.givesModes;
        goesNear_ = r.goesNear;
        savedNew_ |= r.savedAt != savedAt_;
        savedAt_ = r.savedAt;
        knowsTime_ = r.utcMs;
        olderKept_ = r.olderKept && !olderRead_;
        if (!olderKept_) olderIn();   // it has no more of them
        turns().told(place_, r.neighbours);
        haveStatus_ = true;
        haveLevels_ = r.haveLevels;
        havePower_ = r.havePower;
        power_ = r.power;
        gps_ = r.gps;
        haveSaving_ = r.haveSaving;
        saving_ = r.saving;
        detectSum_ = r.detectSum;
        listens_ = r.listens;
        listening_ = r.listens && r.heard.on;
        if (r.heard.changes != heardChanges_ || !listening_) heardRead_ = false;
        heardChanges_ = r.heard.changes;
        if (!listening_) heard_ = who::View();
        memcpy(levels_, r.levels, sizeof levels_);
        haveRace_ = r.haveRace;
        if (r.haveRace) {
            if (r.utcMs && r.utcNtp) wall_.ntp(upMs_, (int64_t)r.utcMs, gate::kNtpErrorMs);
            else if (r.utcMs) wall_.gps(upMs_, (int64_t)r.utcMs, kGpsErrorMs);
            raceSum_ = r.raceSum;
            if (raceSum_ != syncedSum_ && raceSum_ != fetchingSum_) {
                fetchingSum_ = raceSum_;
                needHeader_ = true;
            }
        }
        if (r.seatsSum && slotPages_ == kAllPages && !slotsStale_ && r.seatsSum == gate::seatsSum(slots_))
            for (uint32_t& ms : tunedToMs_) ms = r.nowMs;
        // The seats changed at the timer, or a read of them was given up
        // (the timer answers one only once its scan runs the seats): read
        // them again, once.
        if (!slotsAsked() && !quiet_) {
            bool changed = r.seatsSum && slotPages_ == kAllPages && r.seatsSum != gate::seatsSum(slots_);
            for (uint8_t page = 0; page < gate::kSeats; page += gate::kSlotsPerReply)
                if (changed || !((slotPages_ & ~slotsStale_) & (1u << (page / gate::kSlotsPerReply))))
                    command(gate::kCmdGetSlots, &page, 1, nowMs);
        }
        break;
    case lorapkt::kTypeGatePasses:
        storePasses(r);
        break;
    case lorapkt::kTypeGateOlder:
        storeOlder(r);
        break;
    case lorapkt::kTypeGateSaved:
        storeSaved(r, nowMs);
        break;
    case lorapkt::kTypeGateModes:
        storeModes(r, nowMs);
        break;
    case lorapkt::kTypeGateIdle:
        waiting_ = 0;   // the timer sends passes before this
        break;
    case lorapkt::kTypeGateOta:
        ota_ = r.ota;
        otaBoot_ = r.boot;
        ++otaReplies_;
        break;
    case lorapkt::kTypeGateSlots:
        if (!haveStatus_) break;   // its clock is not known: read again after a status
        for (unsigned i = 0; i < gate::kSlotsPerReply; ++i) {
            const unsigned seat = r.first + i;
            const uint32_t timerMs = timerMs_ + (nowMs - timerAtMs_);
            if (!(slotPages_ >> (r.first / gate::kSlotsPerReply) & 1)) tunedMs_[seat] = timerMs;
            else if (slots_[seat].mhz != r.slots[i].mhz) retuned(seat, timerMs);
            tunedToMs_[seat] = timerMs;
            slots_[seat] = r.slots[i];
        }
        slotPages_ |= (uint8_t)(1u << (r.first / gate::kSlotsPerReply));
        slotsStale_ &= (uint8_t)~(1u << (r.first / gate::kSlotsPerReply));
        break;
    case lorapkt::kTypeGateRace:
        storeRace(r);
        break;
    case lorapkt::kTypeGateDetect:
        storeDetect(r);
        break;
    case lorapkt::kTypeGateFind:
        if (!followFind_ || queued(gate::kCmdFind)) break;   // of a search that is no longer wanted
        find_ = r.find;
        followFind_ = find_.left != 0;
        break;
    case lorapkt::kTypeGateHeard:
        // Another number than the status before it had: the next one has it too.
        heard_ = r.heard;
        for (who::View::Item& h : heard_.items) h.sinceMs = gate::heardSince(h.sinceMs, nowMs - offset_);
        heardChanges_ = r.heard.changes;
        listening_ = r.heard.on;
        heardRead_ = true;
        heardReadMs_ = nowMs;
        break;
    }
    if (!waiting_ && (r.type == lorapkt::kTypeGateStatus || r.type == lorapkt::kTypeGateIdle)) haveEmpty_ = true, emptyMs_ = saidMs;
    followRace(nowMs);
    followDetect(nowMs);
    followFind(nowMs);
    followHeard(nowMs);
    followOlder(nowMs);
    followTime(nowMs);
}

bool Link::toLocalMs(uint32_t timerMs, uint32_t* localMs) const {
    if (!haveOffset_) return false;
    *localMs = timerMs + offset_;
    return true;
}

bool Link::toLocalMs(const StoredPass& p, uint32_t* localMs) const {
    if (p.boot == boot_) return toLocalMs(p.ms, localMs);
    *localMs = p.ms + offsetBefore_;
    return p.boot == bootBefore_;
}

bool Link::askNear(uint32_t fromMs, uint16_t holdMs, uint32_t nowMs) {
    if (!haveOffset_) return false;
    nearKnown_ = false;
    uint8_t args[gate::kNearArgs];
    gate::nearArgs(fromMs - offset_, holdMs, args);
    return near_ = command(gate::kCmdNear, args, sizeof args, nowMs, false, holdMs ? fromMs - nowMs : UINT32_MAX);
}

bool Link::command(uint8_t c, const uint8_t* args, uint8_t n, uint32_t nowMs, bool page, uint32_t leftMs) {
    nowMs = latest(nowMs);
    if (cmdCount_ == kCmds || n > gate::kMaxArgs) return false;
    // A race command goes ahead of seat reads and changes not sent yet, in
    // its order among them: a start never overtakes a format or a clear,
    // which the timer refuses once a round is staged.
    unsigned at = cmdCount_;
    auto first = [](uint8_t k) {
        return k == gate::kCmdRaceStart || k == gate::kCmdRaceStop || k == gate::kCmdRaceFormat ||
               k == gate::kCmdRaceClear || gate::otaCmd(k);
    };
    if (first(c)) {
        at = cmdCount_ && cmds_[0].seq ? 1 : 0;
        while (at < cmdCount_ && first(cmds_[at].cmd)) ++at;
        for (unsigned i = cmdCount_; i > at; --i) cmds_[i] = cmds_[i - 1];
    }
    ++cmdCount_;
    Cmd& q = cmds_[at];
    q.cmd = c;
    q.seq = 0;
    q.argLen = n;
    if (n) memcpy(q.args, args, n);
    q.queuedMs = nowMs;
    // What the link, an update, a LapRF client's settings and the owner's name
    // need is asked again anyway, and would hold up the rest.
    const bool patient = page && c != gate::kCmdRaceStart && c != gate::kCmdUnpair && c != gate::kCmdOwner;
    const uint32_t expire = patient ? kCmdPatienceMs : kCmdExpireMs;
    q.lifeMs = leftMs < expire ? leftMs : expire;
    q.page = page;
    q.told = false;
    q.thisBoot = leftMs != racejson::kNoLimit;
    // The link's own re-reads do not keep it at the fast pace, nor does another speed.
    if (c != gate::kCmdGetDetect && c != gate::kCmdGetHeard && c != gate::kCmdNear) {
        lastCmdMs_ = nowMs;
        haveCmdMs_ = true;
    }
    return true;
}

bool Link::localTime(int64_t* ms) const {
    int minutes;
    if (!wall_.utc(upMs_, ms) || !wall_.zone(&minutes)) return false;
    *ms += minutes * 60000LL;
    return true;
}

// A timer just heard, whose race session is not read yet.
bool Link::reading(uint32_t nowMs) const {
    return boot_ && !quiet_ && linkUp(nowMs) && nowMs - bootAtMs_ < kReadingMs &&
           (!haveStatus_ || (haveRace_ && !haveFormat_));
}

uint32_t Link::news(uint32_t nowMs) const {
    const uint32_t known[] = {
        run_, nextN_, boot_, linkUp(nowMs), reading(nowMs), olderComing(), haveStatus_,
        raceTold_, raceStartMs_, session_, (uint32_t)raceState_, nextMs_, heldRounds_, syncedSum_, haveFormat_,
        cmdCount_, cmdFailed_, cmdLate_, slotPages_, slotsStale_, seatsOn_, detectRead_,
        resting_.known && resting_.value, receiverStopped_.known && receiverStopped_.value, lapRFClient_, lapRFRace_,
    };
    uint32_t h = 2166136261u;
    for (uint32_t x : known) h = (h ^ x) * 16777619u, h ^= h >> 15;
    return h;
}

}  // namespace base
