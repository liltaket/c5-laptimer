// The base station's end of a firmware update for the timer over the gate
// link (firmware/src/ota_proto.h): a package (firmware/tools/ota_package.py)
// held in the base station's flash, the steps that take the timer from its
// image to the package's, each checked before the next, and the JSON the
// update page shows:
//
//   check    the link is up, the modem can carry pieces, the timer answers,
//            no race runs, the battery holds; the part to send (a delta
//            from the image the timer runs, else the whole image)
//   restart  the timer checks the signed manifest and starts its update mode
//   prepare  it erases its other app slot (and checks a delta's from image)
//   fast     both ends switch to a fast modulation; on no answer the next
//            one is tried, and the link's own is never lost
//   send     the pieces, in bursts within the room the acks give
//   verify   the timer checks the new image's hash and the image itself
//   reboot   it starts the new image, which runs on trial
//   confirm  the new image runs and answers: the timer keeps it
//
//   GET  /api/ota   the state (below), POST /api/ota action=start|cancel
//
// An update the link failed can go on where it stopped: for kHoldMs the timer
// stays in update mode ("resumable":true) unless a race starts, and a start with a package that
// has the same part goes on with the pieces it still lacks. Else a step that
// fails says why and ends the update; a timer in update mode, also one found
// so by a base station that has restarted, is told to leave it, and one that starts a new image it cannot keep goes
// back to the old by itself (boot_policy.h). No Arduino here:
// test/test_ota_update.cpp, against the timer's own update code.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base_link.h"
#include "../../firmware/src/ota_manifest.h"
#include "../../firmware/src/ota_proto.h"

namespace base {

// The package's bytes, wherever they are kept.
class Store {
public:
    virtual ~Store() {}
    virtual uint32_t size() const = 0;
    virtual bool read(uint32_t at, uint8_t* out, size_t n) = 0;
};

class Updater {
public:
    static constexpr unsigned kMaxParts = 8;
    static constexpr unsigned kBurst = 24;                 // pieces before an ack
    static constexpr uint32_t kInfoEveryMs = 700;          // asks for the timer's update state
    static constexpr uint32_t kAbortAgainMs = 3000;        // a lost abort told again
    static constexpr uint32_t kPeekAgainMs = 1500;         // what the timer runs, asked again while unanswered
    static constexpr unsigned kPeekTries = 8;
    static constexpr uint32_t kRestartMs = 30000;          // per step, the longest it may take
    static constexpr uint32_t kPrepareMs = 90000;
    static constexpr uint32_t kVerifyMs = 30000;
    static constexpr uint32_t kBootMs = 60000;
    static constexpr uint32_t kConfirmMs = 60000;
    static constexpr uint32_t kSettleMs = 15000;           // the new image runs this long before it is kept
    static constexpr uint32_t kModemMs = 2000;             // the modem confirms a modulation
    static constexpr uint32_t kFallbackMs = 2500;          // no ack this long: back to the link's modulation
    static constexpr unsigned kFastTries = 4;              // ack requests after a switch before giving it up
    static constexpr unsigned kMissesPerMode = 2;          // switches never heard before the next modulation is tried
    static constexpr unsigned kMaxFallbacks = 6;            // with no new piece at the timer between them
    static constexpr uint32_t kHoldMs = 60000;             // the timer waits in update mode for a start again
    static constexpr uint32_t kHoldAskMs = 10000;          // and is asked this often, so it does not leave by itself
    static constexpr int kModemVersion = 6;                // the first modem that carries whole pieces
    static constexpr unsigned kLogLines = 24;

    enum class Step : uint8_t { Idle, Check, Restart, Prepare, Fast, Send, Verify, Reboot, Confirm, Done, Failed };

    // The fast modulations, tried in order (ota::fastAllowed).
    static constexpr air::Modulation kFastModes[] = {{6, 1625000}, {7, 812500}};

    Updater(Link& link, const uint8_t (&key)[ota::kPublicKeyBytes]) : link_(link), key_(key) {}

    // A package in the store: parsed and its signatures checked; false and
    // why if it is not a good one. unload() before the store changes.
    bool load(Store* store, const char** why);
    void unload();
    bool loaded() const { return store_ != nullptr; }
    bool start(uint32_t nowMs, const char** why);
    void cancel(uint32_t nowMs);
    bool active() const { return step_ != Step::Idle && step_ != Step::Done && step_ != Step::Failed; }
    Step step() const { return step_; }
    void tick(uint32_t nowMs);

    // The radio. While the update has the air (fast steps): the packet to
    // send now (its size) or 0, the modem's word on it, and what it heard
    // (true if it was the update's).
    size_t poll(uint32_t nowMs, uint8_t* out, size_t cap);
    void sendDone(bool ok, uint32_t nowMs);
    bool received(const uint8_t* data, size_t n, uint32_t nowMs);
    // The modulation the modem should run, and the one it confirmed.
    const air::Modulation& modemWanted() const { return want_; }
    // The timer has left its pair's channel for everybody's, as far as this
    // one knows (pairs.h): from its restart into update mode until it keeps
    // the new image. The reply that said it restarts may be lost: silence
    // after it was told to counts too.
    bool away(uint32_t nowMs) const;
    // It may have moved without this one hearing of it: during an update, and
    // for a while after one ended.
    bool moving(uint32_t nowMs) const { return tookPart_ && nowMs - partMs_ < kMovingMs; }
    void modemConfigured(const air::Modulation& m) { modemHas_ = m; }

    // The log of the last update, to be kept across restarts: its lines,
    // newline separated (the size written), and a count that changes with
    // every new line. restoreLog() puts kept lines back after a restart.
    static constexpr size_t kLogText = kLogLines * 96;
    size_t logText(char* out, size_t cap) const;
    void restoreLog(const char* text);
    uint32_t logSerial() const { return logSerial_; }
    // A line about the base station's own update, which may go on next to this one (self_turn.h).
    void note(uint32_t nowMs, const char* text) { log(nowMs, "%s", text); }

    // GET: the state; POST: action=start|cancel.
    int api(const char* method, const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len);

    // For tests and the log.
    const char* error() const { return error_; }
    uint32_t acked() const;
    uint32_t piecesSent() const { return sent_; }
    unsigned fallbacks() const { return fallbacks_; }
    const ota::Manifest* sending() const { return part_ < parts_ ? &manifest_[part_] : nullptr; }

private:
    void log(uint32_t nowMs, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
    void addLine(const char* line);
    void fail(uint32_t nowMs, const char* why, bool hold = false);   // hold: the link's fault, the timer may wait
    void tellAbort(uint32_t nowMs);
    void endHold(uint32_t nowMs);
    bool resume(uint32_t nowMs);
    void enter(Step s, uint32_t nowMs);
    void ask(uint8_t cmd, const uint8_t* args, uint8_t n, uint32_t nowMs);
    bool askInfo(uint32_t nowMs);   // true: a fresh update state came since the last ask
    void askUntilTaken(uint8_t cmd, const uint8_t* args, uint8_t n, uint32_t nowMs);
    bool timerRestarted(uint32_t nowMs);
    void allSent(uint32_t nowMs);
    bool fresh() const { return link_.otaReplies() != repliesAtAsk_; }
    void toSlow(uint32_t nowMs);
    void fallback(uint32_t nowMs);
    void nextBurst();
    bool modemOk() const;
    void keepTrial(uint32_t nowMs);
    void peekTimer(uint32_t nowMs);
    void check(uint32_t nowMs);
    void sendStep(uint32_t nowMs);

    Link& link_;
    const uint8_t (&key_)[ota::kPublicKeyBytes];
    Store* store_ = nullptr;
    ota::Manifest manifest_[kMaxParts];
    uint8_t raw_[kMaxParts][ota::kManifestBytes];
    uint32_t offset_[kMaxParts] = {};
    unsigned parts_ = 0, part_ = kMaxParts;

    Step step_ = Step::Idle, failedAt_ = Step::Idle;
    const char* error_ = nullptr;
    char why_[96] = "";
    uint32_t startMs_ = 0, stepMs_ = 0, askMs_ = 0;
    uint32_t repliesAtAsk_ = 0;
    bool asked_ = false;
    bool used_ = false;            // the answer, by askInfo()
    uint16_t bootAtStep_ = 0;
    static constexpr unsigned kGonePolls = 3;
    bool gone_ = false;          // Step::Restart: silent since it was told to
    uint16_t updateBoot_ = 0;    // the timer's boot in update mode
    unsigned timerNo_ = 0;       // Link::timerNo() of all that follows
    uint16_t peekedBoot_ = 0;    // peekTimer: the timer's boot asked about, when, how often
    uint32_t peekMs_ = 0;
    unsigned peeks_ = 0;
    uint8_t oldId_[ota::kIdBytes] = {};
    bool aborted_ = false;
    static constexpr uint32_t kMovingMs = 30000;
    bool tookPart_ = false;      // active or held, last at partMs_
    uint32_t partMs_ = 0;
    bool held_ = false;          // the timer waits in update mode, for the part heldRaw_ is of, since heldMs_
    uint32_t heldMs_ = 0;
    uint32_t failedMs_ = 0;
    uint8_t heldRaw_[ota::kManifestBytes] = {};
    uint16_t nextAtFallback_ = 0;
    bool abortOwed_ = false;     // the timer has not shown yet that it took the abort
    uint16_t abortBoot_ = 0;     // its boot when it was told
    uint16_t trialBoot_ = 0;     // keepTrial: the timer's boot found on a trial image, since when, last told
    uint32_t trialSinceMs_ = 0, trialAskMs_ = 0;
    // fast and send
    air::Modulation want_ = air::kModulation, modemHas_ = air::kModulation;
    unsigned mode_ = 0, tries_ = 0, fallbacks_ = 0, misses_ = 0;
    bool onAir_ = false, txBusy_ = false, waitAck_ = false, lastWantsAck_ = false;
    uint32_t ackDueMs_ = 0, lastAckMs_ = 0, switchMs_ = 0, holdUntilMs_ = 0, reqAtMs_ = 0;
    uint16_t next_ = 0, total_ = 0, highest_ = 0;
    uint8_t room_ = 0;
    uint32_t bits_ = 0;
    uint16_t queue_[kBurst] = {};
    unsigned queued_ = 0, at_ = 0;
    bool wantReq_ = false;
    uint16_t seq_ = 0;
    uint32_t sent_ = 0, resent_ = 0, acks_ = 0, reqs_ = 0;
    // What the timer counted (ota::Ack::heard, badCrc), summed from its
    // second ack on; none from a timer too old to count. Lost: pieces sent
    // after the first ack that the timer neither heard nor got with a bad
    // CRC: never heard at all, lost to a bad header, or unreadable when read.
    uint32_t heard_ = 0, badCrc_ = 0, sentBefore_ = 0;
    uint8_t lastHeard_ = 0, lastBadCrc_ = 0;
    uint32_t lost() const {
        uint32_t told = heard_ + badCrc_, sent = sent_ - sentBefore_;
        return sent > told ? sent - told : 0;
    }
    uint32_t rateMs_ = 0, rateBytes_ = 0;
    float rate_ = 0;   // bytes per second, smoothed
    char log_[kLogLines][96] = {};
    unsigned logNext_ = 0, logCount_ = 0;
    uint32_t logSerial_ = 0;
};

const char* stepName(Updater::Step s);

}  // namespace base
