// The base station's end of the gate link (firmware/src/gate_link.h): when
// to poll the timer, what a reply means, the passes collected, the commands
// waiting for the timer to confirm them, and the JSON API the web page uses.
// The same API answers over the USB network and the USB serial port
// (station/).
//
//   GET  /api/state?since=N   link, timer, seats, and the passes numbered
//                             above N (at most kPassesPerAnswer); a pass has
//                             doubt: 1 when it perhaps is no lap
//                             (laprf::kDoubt), else none
//   POST /api/cmd             cmd=start&delay=ms |
//                             cmd=stop[&start=] (of the round it is for,
//                             firmware/src/race_json.h) |
//                             cmd=slot&seat=0-7&on=0|1&mhz=&t=[&g=0-89] |
//                             cmd=power[&charge=0|1][&max_ma=][&full_mv=] |
//                             cmd=poweroff (only while the timer runs on
//                             its battery) |
//                             cmd=saving[&rest=0|1][&rest_min=1-240]
//                             [&looks_per_s=1-8][&eth_off=0|1]
//                             [&gps_sleep=0|1], what is left out unchanged
//                             (firmware/src/saving_logic.h) |
//                             cmd=start[&delay=ms][&final=1&laps=1-50]
//                             [&by=] (without delay the timer's format's
//                             random one; by is the last moment for it on
//                             the timer's clock) | cmd=format&... |
//                             cmd=session (all three firmware/src/race_json.h) |
//                             cmd=detect&... | cmd=calibrate&...
//                             (firmware/src/detect_json.h; mode, and a step
//                             other than cancel, not while a race runs) |
//                             cmd=find&on=0|1 (firmware/src/channel_finder.h;
//                             on not while a race runs) |
//                             cmd=listen&on=0|1 (firmware/src/who_flies.h) |
//                             cmd=restart (the timer; not while a race runs)
//
// cmd in /api/state: pending, all that wait, the link's own reads too;
// waiting, the page's oldest one that is not settled, null if none: what, ms
// since it was asked for, and sending, false once its time is over and only
// the timer's next answer tells whether it was carried out (kDoubtMs at most);
// failed, how many the page was told of, and error, the last one's text until
// one of its kind goes through; late, how many of the failed ones the timer
// turned out to have carried out after all (error is then taken back).
//
// find in /api/state: the search for a channel (channel_finder.h), as started
// from this base station; null from a timer without it. Its n changes once the
// timer has begun the new search.
// air in /api/state: who the timer hears (who_flies.h), read when somebody
// comes or goes and every kHeardReadMs; null from a timer that cannot listen.
// detect in /api/state: the timer's pass detection (detect_json.h), its
// levels, sens and drop to 16 units (enter is exactly the slot's t while that
// is what starts a pass) and cal_at always null over the link;
// null from an older timer or before it is read.
//
// cmd.error says why the last command of a kind was not carried out: the
// timer did not confirm it, or refused it (an older timer does not say so).
// timer.receiver_stopped is true while the timer's 5.8 GHz receiver has
// stopped, null from an older timer or one that does not say; timer.resting
// while it rests to save power (its levels stand still), null from an older
// timer; link.lost_passes counts the passes the
// timer had to drop before this base station got them.
//
// timer.utc is UTC at timer.now, or null, and timer.utc_from says where it
// comes from: "gps" or "ntp" (a time server), the timer's, or "page", GET and
// POST /api/time
// (firmware/src/wall_time.h, against this base station's clock); timer.laprf
// this base station's LapRF client (laprf_gate.h); race the timer's race
// session as the timer reports it (firmware/src/race_json.h), null from an
// older timer or before it is read. The session is read in pages
// (kCmdGetRace) whenever the status says it changed.
//
// timer.race and timer.start are of the same moment: a new round's state is
// told once its start is known. race_mode says what a null race means: false,
// the timer has no race session (older); null, not read yet. For the first
// seconds after a timer is heard, while its race is being read, GET
// /api/state answers 503 with "reading":true: a page keeps what it shows.
//
// timer.power, timer.gps and timer.saving are hw::formatPower's,
// hw::formatGps's and hw::formatSaving's
// objects (firmware/src/hw_json.h), as the timer last reported them; over
// the link the PoE, input and system voltages and the TS pin are null.
//
// The timer answers the same two itself (firmware/src/webui.cpp); the shape
// is in the page's header comment (web/index.html). Passes keep the timer's
// boot and clock: a page works out laps from them.
// No Arduino here: test/test_base_link.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "lap_copy.h"
#include "../../firmware/src/form.h"
#include "../../firmware/src/gate_link.h"   // the timer's end of the link, shared
#include "../../firmware/src/seal.h"
#include "../../firmware/src/text_out.h"
#include "../../firmware/src/wall_time.h"
#include "turns.h"

namespace base {

// The base station polls again kPollGapMs after each reply, or after the
// longest reply's airtime and kReplyTurnMs past the end of a poll that got
// none: a cycle of a poll and a short reply, about a fifth of a second at
// SF10. Neither end counts its time on the air (lora_air.h). While no timer
// answers it polls about every kSearchGapMs.
//
// Idle (no race, no pass for kBusyAfterPassMs, no passes waiting, no command
// for kBusyAfterCmdMs) it polls every kIdleGapMs instead: each poll and reply
// keeps the timer's transmitter on, half the time at the fast pace. A command
// still goes out at once (the timer's receiver is always on), and the first
// pass of a practice waits at most one idle gap, then the pace is fast again.
constexpr uint32_t kPollGapMs = 10;
constexpr uint32_t kIdleGapMs = 2000;
constexpr uint32_t kBusyAfterPassMs = 5 * 60 * 1000;
constexpr uint32_t kBusyAfterCmdMs = 60 * 1000;
constexpr uint32_t kSearchGapMs = 1000;
constexpr uint32_t kSeekGapMs = 250;     // while an update moves the timer between channels, or it has a guest and seldom listens here
constexpr uint32_t kCallGapMs = 130, kCallSpreadMs = 200;   // while a pair's own timer is silent: it may have a guest
constexpr uint32_t kGuestGapMs = 5000;   // from one word about a guest to the next: theirs may be on the same channel
// One that does not answer takes time from the others of this base station that
// do: after kBesideTries in vain it is asked every kBesideGapMs or so (crew.h),
// and the one in use, whose laps the page shows, every kBesideUseMs: on its own channel
// and on everybody's in turn, so on each about every 4 s. While another set's timer
// answers, kBesideSetsMs, and on everybody's one time in five.
constexpr uint32_t kBesideGapMs = 15000, kBesideUseMs = 1500;
constexpr uint32_t kBesideSetsMs = 5000;
constexpr unsigned kBesideTries = 15;
constexpr uint32_t kTellMs = 7000;      // from a pass until the timer has told it: it may wait for a stronger one first
constexpr uint32_t kReplyTurnMs = 60;   // from a poll's end to its reply's start, at most: UARTs, the timer's work
constexpr uint32_t kCmdExpireMs = 5000;  // a start that comes later than this is worse than none
constexpr uint32_t kCmdPatienceMs = 15000;   // a page's other commands, as on a crowded channel (not the end of a pair: keeper.h, kLeaveMs)
constexpr uint32_t kDoubtMs = 5000;      // so long the page waits to hear whether one that was sent was carried out
constexpr uint32_t kFindReadMs = 500;   // how often a search for a channel is read
constexpr unsigned kSavedPerAnswer = 40;      // of GET /api/laps
constexpr uint32_t kSavedAgainMs = 30000;   // what was not whole of the saved laps is looked for again
constexpr uint32_t kModesAgainMs = 60000;   // the timer is asked for newer power modes
constexpr uint32_t kHeardReadMs = 20000;
constexpr uint32_t kLinkLostMs = 2000;   // or four polls, if longer (four idle gaps more while idle)
// So many polls lost in a row, and only hellos go out until one is answered:
// the two ends may hold different sessions, and somebody who keeps the
// answers away could else gather polls, and play them to the timer one by one
// for as long as each keeps its session alive (keeper.h: kSessionMs).
constexpr unsigned kSilentPolls = 5;
// Other sets on the same channel take turns with this one (turns.h). An
// unpaired one minds the paired only: the packets of the unpaired could be
// its own timer's. Beside others the idle pace is kCrowdMs slower for each, and a
// timer that does not answer is still asked in turn for kAskInTurn polls.
constexpr uint32_t kCrowdMs = 600;
constexpr unsigned kAskInTurn = 16;
constexpr uint32_t kPlaceMs = 2000;   // how much longer a link may be silent for each place in the ring beside its own
constexpr unsigned kDirSamples = 16;     // statuses the loss each way is counted over
constexpr unsigned kPasses = 256;
// A base station that starts during a race is given only the race's passes, so
// new ones do not wait behind the old. It takes them all again, as if it had
// just started, once there is no race and no pass for this long.
constexpr uint32_t kOlderAfterMs = 60000;
constexpr unsigned kPassesPerAnswer = 64;
constexpr unsigned kCmds = 7;
constexpr uint32_t kReadingMs = 15000;      // a timer just heard: its race is read within this
constexpr uint32_t kNoiseStaleMs = 10000;   // the modem's last noise reading, shown this long

// A pass as told (gate::Pass), packed: each link holds kPasses of them.
struct StoredPass {
    uint32_t ms;
    uint16_t boot;   // the timer boot it came from
    uint16_t id;
    uint32_t mhz : 13;    // the seat's channel then, 0 if not known: see channelsFound()
    uint32_t seat : 4;    // gate::kSeats or more: none
    uint32_t peak : 14;   // a reading: 4092 at most
    uint32_t either : 1;  // the seat's channel was changed about then: what was told of it before does not hold

    StoredPass() = default;
    StoredPass(uint16_t from, const gate::Pass& p)
        : ms(p.ms), boot(from), id(p.id), mhz(p.mhz), seat(p.seat < 15 ? p.seat : 15), peak(p.peak < 0x3FFF ? p.peak : 0x3FFF), either(0) {}
    gate::Pass pass() const { return {id, (uint8_t)seat, ms, (uint16_t)peak, (uint16_t)mhz}; }
};
static_assert(sizeof(StoredPass) == 12, "each link holds kPasses of them");

// The answer of an API call, and its status: text, or 400 and why; 500 and
// nothing for what does not fit.
int reply(int status, const char* text, char* out, size_t cap, size_t* len);
int error(const char* why, char* out, size_t cap, size_t* len);

class Link {
public:
    explicit Link(uint16_t net = gate::kDefaultNet) : net_(net), seal_(net), place_(net) { setModulation(air::kModulation); }

    // The timer this link is paired with: from now on every packet is
    // sealed (seal.h) and no other timer is heard. unpair(): any timer
    // again, unsealed. id: the timer's, told with what is known of it.
    void pair(const seal::Pair& p, seal::Random random, uint32_t id = 0);
    void unpair();
    bool paired() const { return seal_.paired(); }
    // How many times pair() and unpair() have made it another timer's link.
    unsigned timerNo() const { return timerNo_; }
    uint32_t timerId() const { return timerId_; }
    // Whose link it is, again the same after another one had it: the pair's
    // net, or everybody's.
    uint16_t net() const { return place_; }
    // The two change timers, and all that is known of each goes along: its
    // session, passes, commands and what it said. An answer on its way too: its
    // net tells whose it is. What is this base station's stays (base_link.cpp).
    void change(Link& other);
    // What the pair is to the timer (keeper.h), once it has said so.
    bool roleKnown() const { return paired() && !seal_.needsHello(); }
    // This one is its guest: only some commands are for it (gate::forGuests).
    bool visits() const { return seal_.said() & seal::kBorrowed; }
    // Somebody else has it, as it said at atMs: the link is down then. To its
    // owner's base station that is a guest, to a guest's its owner.
    struct Guest {
        bool on = false;
        bool round = false;   // one is staged or runs there
        char by[gate::kLentName + 1] = "";
        uint32_t atMs = 0;
        bool other = false;   // to a guest: another guest has it, not its owner
        bool stays = false;   // until its owner takes it back. Older firmware goes back by itself
        bool offKnown = false;   // which of the owner's channels are off meanwhile
        uint8_t offs = 0;
        uint16_t off[gate::kSeats] = {};   // MHz
    };
    const Guest& guest() const { return guest_; }
    static constexpr char kGuestThere[] = "a friend uses the timer: take it back first", kOwners[] = "only its owner may";
    // From now on every poll takes the timer back from its guest, now, which
    // ends their round, or when that is over. Without a pause, but while it
    // waits for a round: it listens here for a moment now and then (keeper.h:
    // kCallEveryMs). Over once it answers as one without a guest.
    enum class Take : uint8_t { No, AfterRound, Now };
    void takeBack(Take how) { taking_ = how; }
    Take taking() const { return taking_; }
    // Whether the timer has said that nobody but its owner may use it, and
    // whether it is one that can (kCmdOnlyOwn).
    bool canOnlyOwn() const { return seal_.said() & seal::kCanOnlyOwn; }
    bool onlyOwn() const { return seal_.said() & seal::kOnlyOwn; }
    // To a guest: the seats that are its owner's, a bit each. -1: not known yet.
    int ownerSeats() const;
    // For the update, whose packets go beside the polls (ota_update.h):
    // sealed in place, its size or 0; opened into out.
    size_t close(uint8_t* packet, size_t n, size_t cap);
    bool open(const uint8_t* data, size_t n, uint8_t* out, size_t* m);

    // The link's modulation, which the poll timing follows.
    void setModulation(const air::Modulation& m);
    const air::Modulation& modulation() const { return mod_; }
    // From the last poll to the one before.
    uint32_t pollCycleMs() const { return cycleMs_; }

    // Every call takes the caller's milliseconds; one older than a call
    // before counts as that one's, as the caller may read its clock before
    // handling what came in.
    // The poll to transmit now (its size), or 0.
    size_t poll(uint32_t nowMs, uint8_t* out, size_t cap);
    // A packet the modem heard, with its RSSI (dBm) and SNR (dB).
    void received(const uint8_t* data, size_t n, int rssi, float snr, uint32_t nowMs);
    // The modem's word on the last poll: sent, or it could not be.
    void sendDone(bool ok, uint32_t nowMs) {
        nowMs = latest(nowMs);
        sending_ = false;
        if (ok) {
            ++sent_;
            sentDone_ = true;
            sentDoneMs_ = nowMs;
            return;
        }
        awaiting_ = false;
        endMs_ = nowMs;
        turns().ended(place_, false, nowMs);
        ++sendFails_;
    }
    // Its last poll waits for that word.
    bool sending() const { return sending_; }
    // Whether that command still waits for the timer, and has not been told as
    // failed; and whether the last one from the page was given up or refused.
    // queued: also after that, until it is sure that it will not be carried out.
    bool waits(uint8_t cmd) const {
        for (unsigned i = 0; i < cmdCount_; ++i)
            if (cmds_[i].cmd == cmd && !cmds_[i].told) return true;
        return false;
    }
    bool failed(uint8_t cmd) const { return failed_[cmd].order; }
    bool queued(uint8_t cmd) const;
    // Polls lost in a row; and whether the last one's answer may still come,
    // so the radio stays where it is.
    unsigned silent() const { return silent_; }
    bool awaiting() const { return awaiting_; }
    // Its last poll was answered, if only by a new session.
    bool answers() const { return polls_ && !silent_ && !awaiting_; }
    // Whether a poll sent on that channel, at that time or later, was answered:
    // the timer was there. Not by its word on a session alone, nor late, nor
    // by one that has a guest or had one just now: it is on the guest's channel too.
    bool answeredOn(uint32_t khz, uint32_t sinceMs) const {
        return answered_.khz == khz && (int32_t)(answered_.askedMs - sinceMs) >= 0;
    }
    void setModem(const char* info);
    // The modem's receiver noise (modem_frame.h: kNoise), dBm.
    void noise(int8_t meanDbm, int8_t peakDbm, uint32_t nowMs) {
        nowMs = latest(nowMs);
        noiseDbm_ = meanDbm;
        noisePeakDbm_ = peakDbm;
        noiseAtMs_ = nowMs;
        haveNoise_ = true;
    }
    // A random number for this start of the base station: pass numbers start
    // again with it, so a page that sees a new one asks for them from 0.
    void setRun(uint32_t run) {
        run_ = run;
        random_ = run ? run : 1;
        own_.seed(random_);
    }
    // The channel the radio is on from now.
    void tuned(uint32_t khz, uint32_t nowMs) { turns().tune(khz, nowMs); }
    // Where the laps saved on the timer's flash are copied to (lap_copy.h),
    // before the first poll. Without one they are not asked for.
    void keepLaps(LapCopy& copy) { copy_ = &copy; }
    void keepModes(LapCopy& copy) { modes_.copy = &copy; }   // the same of its power modes
    // Several timers on one radio: their links share one ring of turns, made
    // before they are paired.
    void share(Turns& t) {
        shared_ = &t;
        setModulation(mod_);
    }
    Turns& ring() { return turns(); }
    // How the links of this base station's other timers stand (crew.h): one
    // answers, and one has something to do. Then this one is asked as often.
    void beside(bool up, bool busy) { besideUp_ = up, besideBusy_ = busy; }
    // It is not the one in use: how often it is asked while it is off. And one
    // that is likely to be off is asked so seldom from the start.
    void offEvery(uint32_t ms) { besideGapMs_ = ms; }
    void likelyOff() { besideTries_ = 1; }
    // Since its last poll began.
    uint32_t sinceAsked(uint32_t nowMs) const { return polls_ ? nowMs - sentMs_ : UINT32_MAX; }
    // Its timer takes the faster speed (gate::kCmdNear), and the signal to
    // choose it by: the weaker way's SNR in dB, averaged. False: not known.
    bool goesNear() const { return haveStatus_ && goesNear_; }
    bool snr(float* db) const {
        if (!meanDown_.known || !meanUp_.known) return false;
        *db = meanDown_.db < meanUp_.db ? meanDown_.db : meanUp_.db;
        return true;
    }
    // The timer is to be at that speed from fromMs on, while its polls are at
    // most holdMs apart. Done once it knows.
    bool askNear(uint32_t fromMs, uint16_t holdMs, uint32_t nowMs);
    bool knowsNear() const { return nearKnown_ && !waits(gate::kCmdNear); }
    // It was asked, and it has not ended here.
    bool near() const { return near_; }
    void endNear() { near_ = false; }
    // No polls: the timer would not hear them now.
    void hush(bool on) { hushed_ = on; }
    bool hushed() const { return hushed_; }
    // This base station's LapRF client (laprf_gate.h): whether one is
    // connected and its race state. A race keeps the link busy.
    void setLapRF(bool client, uint8_t race) {
        lapRFClient_ = client;
        lapRFRace_ = race;
    }

    // Queues a command for the timer; false if the queue is full. Race
    // starts and stops, and update commands (ota_update.h), go ahead of
    // seat reads and changes not sent yet.
    // page: from the page, which cmd.error tells when it is not carried out.
    // leftMs: not sent later than that, nor to the timer after a restart
    // (racejson::kNoLimit: only its own time).
    bool command(uint8_t cmd, const uint8_t* args, uint8_t n, uint32_t nowMs, bool page = false,
                 uint32_t leftMs = UINT32_MAX);

    // A firmware update (ota_update.h). While paused the link sends no polls
    // (the update has the air); while quiet it reads no seats by itself
    // (the timer in update mode has none). heardUpdate: the timer answered
    // the update, so the link counts as up.
    void pause(bool on) { paused_ = on; }
    bool paused() const { return paused_; }
    // The radio leaves for something else (a simulator): an answer on its way
    // is not waited for and not lost, so once back it asks at once.
    void radioLeaves() {
        awaiting_ = false;
        turns().dropped(place_);
    }
    void quiet(bool on) { quiet_ = on; }
    // From an update's start to its end: the page's commands are refused, as
    // the timer in update mode times nothing and restarts before it is over.
    void updating(bool on) { updating_ = on; }
    // The timer may be on either of two channels (pairs.h): a quicker search.
    void seeking(bool on) { seeking_ = on; }
    void heardUpdate(uint32_t nowMs) {
        nowMs = latest(nowMs);
        lastReplyMs_ = endMs_ = nowMs;
        lastReplyIdle_ = false;
    }
    // The timer's last update state (gate link kTypeGateOta), its boot, and
    // how many have come. Known: it is of the timer's start now running.
    bool otaKnown() const { return otaBoot_ && otaBoot_ == boot_; }
    const ota::Info& otaInfo() const { return ota_; }
    uint32_t otaReplies() const { return otaReplies_; }
    uint16_t otaBoot() const { return otaBoot_; }
    // What the last status said.
    bool haveStatus() const { return haveStatus_; }
    const hw::Power* power() const { return haveStatus_ && havePower_ ? &power_ : nullptr; }
    unsigned waiting() const { return waiting_; }
    const char* modem() const { return modem_; }

    // One API request. form: the query (GET) or the form body (POST).
    // Returns the HTTP status; the JSON body is in out (len bytes).
    int api(const char* method, const char* path, const char* form, uint32_t nowMs, char* out, size_t cap,
            size_t* len);

    // Its members of GET /api/timers (crew.h), without braces: how many bytes,
    // 0: no room.
    size_t brief(uint32_t nowMs, char* out, size_t cap) const;

    // Another number when there is something a page should know at once: a
    // pass, the race, a command's result. Not for levels, which always move.
    uint32_t news(uint32_t nowMs) const;

    // For tests and logs.
    bool linkUp(uint32_t nowMs) const {
        bool idle = lastReplyIdle_ || !busy(nowMs);
        const uint32_t others = turns().places(nowMs);
        return boot_ && nowMs - lastReplyMs_ < linkLostMs_ + others * kPlaceMs + (idle ? 4 * (kIdleGapMs + others * kCrowdMs) : 0);
    }
    // The timer answered within the last ms, whether or not the link counts as up.
    bool heardWithin(uint32_t nowMs, uint32_t ms) const { return boot_ && nowMs - lastReplyMs_ < ms; }
    // Something for the timer to do soon (see kIdleGapMs), or for another one here.
    bool busy(uint32_t nowMs) const { return besideBusy_ || busyItself(nowMs); }
    bool busyItself(uint32_t nowMs) const;
    // Somebody flies there or is about to, or did a moment ago.
    bool flown(uint32_t nowMs) const;
    // Whether it is time for the next poll, if the turn is its own.
    // It stays so until that poll: what makes the gap longer meanwhile is for
    // the next one, or its turn would come and go while it waits.
    bool due(uint32_t nowMs) const {
        if (awaiting_ || paused_) return false;
        return due_ = due_ || !polls_ || nowMs - endMs_ >= gap(nowMs);
    }
    uint16_t boot() const { return boot_; }
    uint8_t race() const { return race_; }
    // Why a race keeps the timer from a firmware update now, or null: a
    // round, auto-start counting down, or this base station's LapRF client.
    const char* raceHold() const;
    // The same, but a round counts only while the timer answers: what one said
    // that is gone, off or taken back would hold everything up for ever.
    const char* raceHold(uint32_t nowMs) const { return linkUp(nowMs) || lapRFRace_ ? raceHold() : nullptr; }
    // A round staged or running, or a start queued, and no stop queued.
    bool roundOn() const;
    // The passes' numbers, from 1: they start again with a new passRun().
    uint32_t passCount() const { return nextN_ - 1; }
    uint32_t passRun() const { return run_; }
    const StoredPass* pass(uint32_t n) const;
    // After a start of this base station the newest passes come first. While
    // this is true the older ones are read (kCmdGetOlder); then all get new
    // numbers, in order. Not those of a timer that started while this one ran
    // and has told another base station since: they would not go in front of
    // number 1, which is from before that start.
    bool olderComing() const { return olderKept_ && givesOlder_ && !passesFrom1_; }
    // Passes from when this base station did not know the seat's channel get it
    // from the saved laps, once those are read. Another number: some have, or
    // turned out to be such passes.
    uint32_t channelsFound() const { return channelsFound_; }
    // Those already read then, in one row with number 1: 0 is the one before
    // it. Null: not read yet, or fallen out again.
    const StoredPass* older(unsigned k) const {
        return k < older_ && nextN_ + k <= kPasses ? &passes_[(0u - k - shift_) % kPasses] : nullptr;
    }
    unsigned olderRead() const { return older_; }
    // The timer's pass detection, or null: not read yet, changed since it was,
    // or an older timer.
    const gate::Detect* detect() const { return detectSum_ && detectSum_ == detectRead_ ? &detect_ : nullptr; }
    // Who the timer hears, as read at readMs. Null: not read, or it cannot listen.
    const who::View* heard(uint32_t* readMs) const {
        *readMs = heardReadMs_;
        return listens_ && heardRead_ ? &heard_ : nullptr;
    }
    // The timer's seats once all have been read back, else null.
    const gate::Slot* slots() const { return slotPages_ == kAllPages ? slots_ : nullptr; }
    // A time on the timer's clock (a pass's ms) on this clock (nowMs), false
    // before a status reply from this timer boot. The offset is the smallest
    // seen, the reply that came quickest; it may creep up 1 ms per 10 s, as
    // the two crystals drift apart. A reply's time on the air is not in it, or
    // two timers' clocks would differ by how long theirs are.
    bool toLocalMs(uint32_t timerMs, uint32_t* localMs) const;
    // Of a pass, also one from the timer's start before this one.
    bool toLocalMs(const StoredPass& p, uint32_t* localMs) const;
    // All passes up to then, on the timer's clock, are here; false: not known.
    bool sentUpTo(uint32_t* timerMs) const {
        if (!haveOffset_ || !haveEmpty_ || emptyMs_ - offset_ < kTellMs) return false;
        *timerMs = emptyMs_ - offset_ - kTellMs;
        return true;
    }
    // The timer's race session as last read, null before (or from an older
    // timer); rounds the oldest first.
    const racelogic::Format* raceFormat() const { return haveRace_ && haveFormat_ ? &format_ : nullptr; }
    unsigned roundCount() const { return haveRace_ && haveFormat_ ? heldRounds_ : 0; }
    const racelogic::Round& round(unsigned i) const { return rounds_[i]; }
    // Whether the session as held is the one the timer's last status named.
    bool raceCurrent() const { return haveRace_ && haveFormat_ && syncedSum_ == raceSum_; }
    // It has changed, or is not read yet. Never with a timer that has none.
    bool raceStale() const { return haveRace_ && !raceCurrent(); }
    unsigned pendingCommands() const { return cmdCount_; }
    uint32_t failedCommands() const { return cmdFailed_; }
    uint32_t lateCommands() const { return cmdLate_; }   // told as failed, and carried out after all
    // How many changes to this seat the timer has confirmed.
    uint32_t seatSets(unsigned seat) const { return seatSets_[seat]; }
    // Whether the seat has been read since the last one of them.
    bool seatRead(unsigned seat) const { return !(slotsStale_ >> (seat / gate::kSlotsPerReply) & 1); }
    uint32_t lostPasses() const { return lostPasses_; }
    // The time of day, as of the last call with a clock.
    walltime::Clock& wall() { return wall_; }
    // With the time zone of the page that last agreed; false if either is unknown.
    bool localTime(int64_t* ms) const;

private:
    static constexpr uint32_t kGpsErrorMs = 50;   // of a time heard over the link
    static constexpr uint8_t kAllPages = (1u << (gate::kSeats / gate::kSlotsPerReply)) - 1;
    static constexpr uint32_t kOffsetCreepMs = 10000;
    static_assert(racelogic::kRounds <= 32, "a bit per round");
    static constexpr unsigned kDone = 8;
    struct Cmd {
        uint8_t cmd, seq, argLen;
        uint8_t args[gate::kMaxArgs];
        uint32_t queuedMs;
        uint32_t lifeMs;   // not sent later than this after queuedMs
        bool page;
        bool thisBoot;     // not for the timer once it has restarted
        bool told;         // the page, that it failed
    };

    void store(const gate::Pass& p);
    void popCommand(unsigned i = 0);
    void tellFailed(Cmd& c);
    void giveUp(unsigned i);
    bool slotsAsked() const;   // a seat read or change still queued
    bool raceAsked() const;    // a read of the session still queued
    void followDetect(uint32_t nowMs);
    void storeDetect(const gate::Reply& r);
    void findEnded();
    void followFind(uint32_t nowMs);
    void followHeard(uint32_t nowMs);
    void followRace(uint32_t nowMs);
    void storeRace(const gate::Reply& r);
    unsigned raceTail() const { return pendRoundsCount_ > gate::kRoundsPerReply ? pendRoundsCount_ - gate::kRoundsPerReply : 0; }
    unsigned nextRound() const;   // the next round index to read, pendRoundsCount_ when none is missing
    void noteRefusal(const gate::Reply& r);
    bool reading(uint32_t nowMs) const;
    uint32_t random();
    bool olderDue(uint32_t nowMs) const;
    bool savedDue(uint32_t nowMs) const;
    void storeSaved(const gate::Reply& r, uint32_t nowMs);
    void findChannels();
    void retuned(unsigned seat, uint32_t timerMs);
    void lacksChannel() { noChannel_ = savedNew_ = true; }
    uint16_t mhzAt(unsigned seat, uint32_t timerMs) const;
    bool sendClear(laps::Place to, uint32_t nowMs);
    void followTime(uint32_t nowMs);
    bool modesDue(uint32_t nowMs) const;
    void storeModes(const gate::Reply& r, uint32_t nowMs);
    int savedModes(const char* form, char* out, size_t cap, size_t* len);
    uint8_t takeSeq();
    // Where its laps are, 0: not known yet. Never where another timer's are.
    uint16_t savedArea() const { return copy_ ? copy_->areaOf(timerId_, savedArea_) : 0; }
    bool savedClearing() const;
    int savedLaps(const char* form, char* out, size_t cap, size_t* len);
    int clearSaved(const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len);
    void followOlder(uint32_t nowMs);
    void storeOlder(const gate::Reply& r);
    void olderIn();
    StoredPass& place(uint32_t n) { return passes_[(n - shift_) % kPasses]; }
    void passesFromStart();
    void forgetTimer();
    void forgetStart();
    void savedAnew();
    void forgetSaved();
    void heardGuest(const gate::Reply& r, uint32_t nowMs);
    void lostPoll(uint32_t nowMs);
    uint32_t gap(uint32_t nowMs) const;
    uint32_t latest(uint32_t nowMs) {
        if (!haveLatest_ || (int32_t)(nowMs - latestMs_) > 0) {
            upMs_ += haveLatest_ ? nowMs - latestMs_ : nowMs;
            latestMs_ = nowMs;
            haveLatest_ = true;
        }
        return latestMs_;
    }
    uint32_t latestMs_ = 0;
    int64_t upMs_ = 0;       // latestMs_ that does not wrap
    walltime::Clock wall_;   // against upMs_
    bool haveLatest_ = false;
    void storePasses(const gate::Reply& r);
    void countDirections(const gate::Reply& r);
    void countBad(const gate::Reply& r);
    int state(const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len) const;
    void timerId(TextOut& j) const;
    void age(TextOut& j, uint32_t nowMs) const;
    void toTimer(TextOut& j) const;
    void fromTimer(TextOut& j) const;
    int cmd(const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len);

    uint16_t net_;
    seal::Base seal_;
    uint16_t place_;         // the net this link has on the air
    unsigned silent_ = 0;    // polls lost in a row
    unsigned timerNo_ = 0;
    uint32_t timerId_ = 0;   // 0: not known, or none
    Guest guest_;
    Take taking_ = Take::No;
    bool calls() const { return taking_ == Take::Now || (taking_ == Take::AfterRound && !guest_.round); }
    uint16_t seatMhz_[gate::kSeats] = {};   // those that were on before the guest, or 0
    bool seatsWere_ = false;
    uint32_t quietMs_ = 0, quietFromMs_ = 0;   // answers to another base station's pairing are due
    uint32_t searchMs_ = kSearchGapMs;  // the gap while it searches: random, and longer beside others
    Turns own_;
    Turns* shared_ = nullptr;   // instead of its own
    bool besideUp_ = false, besideBusy_ = false;
    uint32_t besideGapMs_ = kBesideUseMs;
    unsigned besideTries_ = kBesideTries;
    Turns& turns() { return shared_ ? *shared_ : own_; }
    const Turns& turns() const { return shared_ ? *shared_ : own_; }
    void hearOthers(const uint8_t* data, size_t n, uint32_t nowMs);
    bool helloNow_ = false;  // the timer asked for one
    bool resync_ = false;    // a new session: no command until a reply tells the timer's last command number
    air::Modulation mod_;
    uint32_t replyWaitMs_ = 0, linkLostMs_ = 0;
    // the timer
    uint16_t boot_ = 0;
    uint16_t lastId_ = 0;   // newest pass id held from boot_
    uint8_t race_ = 0, seatsOn_ = 0, waiting_ = 0;
    uint8_t raceTold_ = 0;   // the race state raceStartMs_ goes with
    uint32_t bootAtMs_ = 0;  // when boot_ was first heard
    uint32_t timerMs_ = 0, timerAtMs_ = 0, raceStartMs_ = 0;
    bool haveOffset_ = false;
    uint32_t offset_ = 0, offsetAtMs_ = 0;   // this clock minus the timer's
    uint16_t bootBefore_ = 0;       // its start before this one, if the clock of that was known
    uint32_t offsetBefore_ = 0;
    bool haveEmpty_ = false;   // it last had no pass to send at emptyMs_, here
    uint32_t emptyMs_ = 0;
    bool haveStatus_ = false, haveLevels_ = false, havePower_ = false, haveSaving_ = false;
    hw::Power power_;
    hw::SavingSettings saving_;
    hw::GpsBrief gps_;
    hw::Opt<bool> resting_;
    hw::Opt<bool> receiverStopped_;
    uint16_t levels_[gate::kSeats] = {};
    gate::Slot slots_[gate::kSeats];
    uint32_t tunedMs_[gate::kSeats] = {};   // the timer's clock when its channel was first read as it is: before that it may have been another
    uint32_t tunedToMs_[gate::kSeats] = {};   // and when it was last sure to be that still
    uint8_t slotPages_ = 0;   // bit per page of kSlotsPerReply seats received
    uint8_t slotsStale_ = 0;  // and per page changed since it was received
    // the timer's race session (kCmdGetRace): published only once its rounds are all in
    bool haveRace_ = false;      // the status carries the race part (not an older timer)
    uint8_t raceSum_ = 0;        // as the last status said
    uint8_t syncedSum_ = 0;      // the sum the session held was read for, 0 none
    uint8_t fetchingSum_ = 0;    // the sum a read under way is for, 0 none
    bool needHeader_ = false;
    bool haveFormat_ = false;    // a whole session snapshot has come this boot
    uint8_t session_ = 0;
    racelogic::State raceState_ = racelogic::State::Idle;
    racelogic::Format format_;
    uint32_t nextMs_ = 0;
    unsigned heldRounds_ = 0;    // rounds_ published, from index 0
    racelogic::Round rounds_[racelogic::kRounds];
    // Incoming snapshot staged until it has every round.
    uint8_t pendSession_ = 0;
    racelogic::State pendState_ = racelogic::State::Idle;
    racelogic::Format pendFormat_;
    uint32_t pendNextMs_ = 0;
    unsigned pendRoundsCount_ = 0;   // the timer's round count, from the header
    uint32_t pendHave_ = 0;          // bit per round index in pendRounds_
    racelogic::Round pendRounds_[racelogic::kRounds];
    bool lapRFClient_ = false;
    uint8_t lapRFRace_ = 0;
    uint32_t random_ = 1;
    // the link
    bool seeking_ = false;
    bool awaiting_ = false, sentDone_ = false, sending_ = false;
    mutable bool due_ = false;
    uint32_t sentMs_ = 0, sentDoneMs_ = 0, lastReplyMs_ = 0;
    uint32_t sentKhz_ = 0;   // where the last poll went
    struct Answered {
        uint32_t khz = 0, askedMs = 0;   // khz 0: none yet
    } answered_;             // the last poll that was
    bool lastReplyIdle_ = false;   // the last reply came while idle: its link-lost time is longer
    uint32_t lastPassMs_ = 0, lastCmdMs_ = 0;
    bool havePassMs_ = false, haveCmdMs_ = false;
    uint32_t endMs_ = 0;     // the last poll answered, given up or not sent
    uint32_t cycleMs_ = 0;   // from the poll before the last to the last
    uint32_t rttMs_ = 0, rttMaxMs_ = 0;   // poll to reply, the last and the longest
    uint32_t polls_ = 0, sent_ = 0, replies_ = 0, lost_ = 0, sendFails_ = 0, foreign_ = 0, gaps_ = 0, lostPasses_ = 0;
    bool olderKept_ = false;     // the timer keeps passes from before those it sent
    bool givesOlder_ = false;    // and answers kCmdGetOlder; an older timer sends all again
    bool olderRead_ = false;     // all of them are here, or as many as there is room for
    bool fromStart_ = false;     // the next poll names no boot, as a base station that has just started
    bool passesFrom1_ = false;   // boot_ started while this base station ran: its passes count from 1
    uint32_t lossBits_ = 0;
    unsigned lossSeen_ = 0;
    int rssi_ = 0, upRssi_ = 0;
    float snr_ = 0, upSnr_ = 0;
    struct Mean {
        float db = 0;
        bool known = false;
        void add(float v, float part) { db = known ? db + (v - db) * part : v, known = true; }
    } meanDown_, meanUp_;   // over about 8 replies, and 4 statuses
    bool goesNear_ = false, near_ = false, nearKnown_ = false, hushed_ = false;
    bool haveUpSnr_ = false;
    int8_t noiseDbm_ = 0, noisePeakDbm_ = 0;
    uint32_t noiseAtMs_ = 0;
    bool haveNoise_ = false;
    // Each way: per status, polls the modem sent, the timer heard, and
    // replies that came back, since the status before.
    struct DirSample {
        uint16_t sent, heard, replies;
    };
    DirSample dir_[kDirSamples] = {};
    unsigned dirCount_ = 0, dirNext_ = 0;
    bool haveHeard_ = false;
    uint8_t lastHeard_ = 0;
    uint32_t sentAtStatus_ = 0, repliesAtStatus_ = 0;
    // Bad packets the timer's radio has heard since its first status after its start.
    bool haveBad_ = false;
    uint8_t lastBadCrc_ = 0, lastBadHeader_ = 0;
    uint32_t badCrc_ = 0, badHeader_ = 0;
    uint16_t seq_ = 0;
    char modem_[64] = "";
    // commands, oldest first
    Cmd cmds_[kCmds];
    unsigned cmdCount_ = 0;
    uint8_t nextSeq_ = 1;
    uint32_t cmdFailed_ = 0, cmdLate_ = 0;
    // The page's commands the timer did not confirm (why None) or refused,
    // one per kind (a seat change: per seat), until one of its kind is
    // carried out. The latest is the one told.
    struct Failed {
        uint32_t order = 0;   // 0: none
        gate::Refusal why = gate::Refusal::None;
    } failed_[gate::kCmdLast + 1 + gate::kSeats];
    static unsigned kindOf(uint8_t cmd, const uint8_t* args);
    void commandFailed(unsigned kind, gate::Refusal why);
    void addError(char* out, size_t cap) const;
    // The last commands the timer confirmed, which a refusal names by number,
    // and the refusal seen last, so an old one is not taken for a new.
    struct Done {
        uint8_t seq, kind;   // kind 0: not the page's
    } done_[kDone] = {};
    unsigned doneNext_ = 0;
    uint8_t refusedSeen_ = 0;
    uint32_t seatSets_[gate::kSeats] = {};
    // The laps saved on the timer. They are read with the polls of the idle
    // pace, which none of it makes faster, and never while somebody flies.
    LapCopy* copy_ = nullptr;
    bool givesSaved_ = false;    // the timer has them, and this base station may
    uint8_t savedAt_ = 0;        // as the last status said
    bool noChannel_ = false;     // a pass held is without its channel: they are wanted sooner
    uint32_t channelsFound_ = 0;
    bool savedNew_ = false;      // there are newer ones, or may be, than when the last reading began
    bool savedRead_ = false;     // read down from the newest, as far as they are wanted
    laps::Place savedAsk_ = 0;   // what comes before this place is asked for next
    uint32_t savedMs_ = 0;       // when it last answered so
    uint16_t savedArea_ = 0;     // 0: this timer has not said
    bool savedClearing_ = false, savedMissing_ = false;   // as it said last; missing also: not all could be stored here, or none
    bool knowsTime_ = false;     // the timer does, by its last status
    laps::Record told_;          // the time it was told, for the date of its laps; Kind::None: not yet
    // The timer's power modes, read after the laps and as they are.
    struct Modes {
        LapCopy* copy = nullptr;
        bool gives = false;       // the timer has them, and this base station may
        bool read = false;        // down from the newest, as far as they are wanted
        bool changed = false;     // the status says that there is a new one
        bool missing = false;     // on the timer, as it said last, or not stored here
        laps::Place ask = 0;      // what comes before this place is asked for next
        uint32_t ms = 0;          // when it last answered
        uint16_t area = 0;        // 0: this timer has not said
        bool seen = false;        // it has given its newest: on its clock, in that start
        uint16_t seenBoot = 0;
        uint32_t seenMs = 0;
    } modes_;
    laps::Place clearTo_ = 0;    // the page asked for it, and it has not come back from the timer
    // updates
    bool paused_ = false, quiet_ = false, updating_ = false;
    ota::Info ota_;
    uint32_t otaReplies_ = 0;
    uint16_t otaBoot_ = 0;
    // the timer's pass detection (kCmdGetDetect): published once both pages
    // of one detectSum are in
    uint8_t detectSum_ = 0;    // as the last status said, 0: an older timer, or unknown yet
    uint8_t detectRead_ = 0;   // the sum detect_ was read for, 0 none
    uint8_t detectPend_ = 0;   // the sum of the pages in pending_
    uint8_t detectPages_ = 0;  // bit per page in pending_
    gate::Detect detect_, pending_;
    // The search for a channel, read (kCmdGetFind) every kFindReadMs from the
    // page's cmd=find until it is over.
    find::View find_;
    bool followFind_ = false;
    uint32_t findReadMs_ = 0;
    // who flies: as the last status said, and as read (kCmdGetHeard)
    bool listens_ = false, listening_ = false, heardRead_ = false;
    uint8_t heardChanges_ = 0;
    uint32_t heardReadMs_ = 0;
    who::View heard_;
    // passes
    StoredPass passes_[kPasses];   // number n at place(n)
    uint32_t nextN_ = 1;
    uint32_t shift_ = 0;
    unsigned older_ = 0;       // read before number 1, not numbered yet
    uint16_t firstId_ = 0;     // the oldest pass id held from boot_; ids go round, so 0 is one too
    bool haveIds_ = false;     // firstId_ and lastId_ are of passes
    uint32_t run_ = 0;
};

// Form helpers (shared with the HTTP glue): the value of key in
// "a=1&b=2", false if absent or not a whole number (firmware/src/form.h).
inline bool formInt(const char* form, const char* key, long* out) { return form::integer(form, key, out); }
inline bool formText(const char* form, const char* key, char* out, size_t cap) {
    return form::text(form, key, out, cap);
}

}  // namespace base
