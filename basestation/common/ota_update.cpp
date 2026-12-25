#include "ota_update.h"

#include "../../firmware/src/ota_device.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace base {

constexpr air::Modulation Updater::kFastModes[];

namespace {

constexpr unsigned kModes = sizeof Updater::kFastModes / sizeof Updater::kFastModes[0];
constexpr uint8_t kPackageMagic[4] = {'C', '5', 'U', 'P'};
constexpr uint8_t kPackageVersion = 1;
constexpr uint32_t kCheckMs = 10000;
// A start takes a link that answered this recently: writing a package to flash
// holds the base station's loop for seconds, so it polled nothing meanwhile.
// The check step finds out whether the timer is still there.
constexpr uint32_t kStartHeardMs = 30000;
constexpr uint32_t kTakeFastMs = 30000;   // the timer takes the fast modulation command
constexpr uint32_t kFastMs = 10000;       // the timer is heard on it, also when the modem says nothing of a packet
constexpr uint32_t kAckTurnMs = 60;       // a burst's end to its ack's end, past the ack's own air time
constexpr uint32_t kRoomWaitMs = 40;      // the timer had no room: ask again this much later

// Plain text for JSON: printable ASCII, no quotes or backslashes.
void clean(char* s) {
    for (; *s; ++s)
        if (*s < ' ' || *s > '~' || *s == '"' || *s == '\\') *s = '?';
}

void hex(const uint8_t* p, size_t n, char* out) {
    for (size_t i = 0; i < n; ++i) snprintf(out + 2 * i, 3, "%02x", p[i]);
}

const char* errorText(ota::Error e) {
    switch (e) {
    case ota::Error::None: return "no error";
    case ota::Error::BadManifest: return "the timer does not understand the update (firmware too old?)";
    case ota::Error::BadSignature: return "the update is not signed with the timer's key";
    case ota::Error::Racing: return "a race, auto-start or LiveTime is running, or passes wait to be sent";
    case ota::Error::Battery: return "the timer's battery is too low for an update";
    case ota::Error::OnTrial: return "the timer's image is still on trial";
    case ota::Error::TooBig: return "the image is larger than the timer's app slot";
    case ota::Error::WrongFrom: return "the delta is for another image than the timer runs";
    case ota::Error::FromHash: return "the timer's image does not match the delta's";
    case ota::Error::Flash: return "the timer could not write its flash";
    case ota::Error::Payload: return "the update did not unpack on the timer";
    case ota::Error::Size: return "the new image came out the wrong size";
    case ota::Error::Hash: return "the new image's hash does not match";
    case ota::Error::Image: return "the new image failed the timer's image check";
    case ota::Error::NotNow: return "the timer was not ready for that step";
    case ota::Error::BadModulation: return "the timer refused the fast modulation";
    case ota::Error::Timeout: return "the timer heard nothing for too long and left update mode";
    case ota::Error::Memory: return "the timer has no memory for the update";
    }
    return "unknown error";
}

// Appends to a fixed buffer; remembers running out of room.
struct Json {
    char* out;
    size_t cap, n = 0;
    bool full = false;
    void add(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        if (full) return;
        va_list ap;
        va_start(ap, fmt);
        int m = vsnprintf(out + n, cap - n, fmt, ap);
        va_end(ap);
        if (m < 0 || (size_t)m >= cap - n) {
            full = true;
            return;
        }
        n += (size_t)m;
    }
};

int reply(int status, const char* text, char* out, size_t cap, size_t* len) {
    int m = snprintf(out, cap, "%s", text);
    *len = m < 0 ? 0 : ((size_t)m < cap ? (size_t)m : cap - 1);
    return status;
}

}  // namespace

const char* stepName(Updater::Step s) {
    switch (s) {
    case Updater::Step::Idle: return "idle";
    case Updater::Step::Check: return "check";
    case Updater::Step::Restart: return "restart";
    case Updater::Step::Prepare: return "prepare";
    case Updater::Step::Fast: return "fast";
    case Updater::Step::Send: return "send";
    case Updater::Step::Verify: return "verify";
    case Updater::Step::Reboot: return "reboot";
    case Updater::Step::Confirm: return "confirm";
    case Updater::Step::Done: return "done";
    case Updater::Step::Failed: return "failed";
    }
    return "unknown";
}

void Updater::log(uint32_t nowMs, const char* fmt, ...) {
    char text[sizeof log_[0] - 12];   // room for the time in front
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    clean(text);
    uint32_t t = active() || step_ == Step::Done || step_ == Step::Failed ? nowMs - startMs_ : 0;
    char line[sizeof log_[0]];
    snprintf(line, sizeof line, "%lu.%lu s %s", (unsigned long)(t / 1000), (unsigned long)(t % 1000 / 100), text);
    addLine(line);
    ++logSerial_;
}

void Updater::addLine(const char* line) {
    snprintf(log_[logNext_], sizeof log_[0], "%s", line);
    clean(log_[logNext_]);
    logNext_ = (logNext_ + 1) % kLogLines;
    if (logCount_ < kLogLines) ++logCount_;
}

size_t Updater::logText(char* out, size_t cap) const {
    size_t n = 0;
    if (cap) out[0] = 0;
    for (unsigned k = 0; k < logCount_; ++k) {
        int m = snprintf(out + n, cap - n, "%s\n", log_[(logNext_ + kLogLines - logCount_ + k) % kLogLines]);
        if (m < 0 || (size_t)m >= cap - n) break;
        n += (size_t)m;
    }
    if (cap) out[n] = 0;
    return n;
}

void Updater::restoreLog(const char* text) {
    logCount_ = logNext_ = 0;
    while (*text) {
        size_t len = strcspn(text, "\n");
        char line[sizeof log_[0]];
        snprintf(line, sizeof line, "%.*s", (int)len, text);
        if (len) addLine(line);
        text += len + (text[len] == '\n');
    }
    if (logCount_) addLine("(the base station restarted)");
}

bool Updater::load(Store* store, const char** why) {
    unload();
    uint8_t head[8];
    if (!store || store->size() < sizeof head || !store->read(0, head, sizeof head)) return *why = "empty package", false;
    if (memcmp(head, kPackageMagic, 4) || head[4] != kPackageVersion) return *why = "not an update package", false;
    unsigned count = head[5];
    if (!count || count > kMaxParts) return *why = "a package with no parts, or too many", false;
    uint32_t at = sizeof head;
    for (unsigned i = 0; i < count; ++i) {
        if (at + ota::kManifestBytes > store->size() || !store->read(at, raw_[i], ota::kManifestBytes) ||
            !ota::decode(raw_[i], ota::kManifestBytes, manifest_[i]))
            return *why = "damaged package", false;
        if (!ota::verify(raw_[i], key_)) return *why = "not signed with the timer's key", false;
        offset_[i] = at + ota::kManifestBytes;
        at = offset_[i] + manifest_[i].payloadSize;
        if (at > store->size() || at < offset_[i]) return *why = "damaged package", false;
        if (i && memcmp(manifest_[i].id, manifest_[0].id, ota::kIdBytes))
            return *why = "a package of more than one image", false;
    }
    if (at != store->size()) return *why = "damaged package", false;
    store_ = store;
    parts_ = count;
    return true;
}

void Updater::unload() {
    store_ = nullptr;
    parts_ = 0;
    part_ = kMaxParts;
}

bool Updater::modemOk() const {
    const char* v = strstr(link_.modem(), "c5-gate-modem ");
    return v && atoi(v + 14) >= kModemVersion;
}

bool Updater::start(uint32_t nowMs, const char** why) {
    if (active()) return *why = "an update is running", false;
    if (!store_) return *why = "no package loaded", false;
    if (link_.lent().on) return *why = "the timer is lent: take it back first", false;
    if (link_.borrowed()) return *why = "the timer is borrowed: only its owner's base station updates it", false;
    if (!link_.linkUp(nowMs) && !link_.heardWithin(nowMs, kStartHeardMs)) return *why = "no link to the timer", false;
    if (!modemOk()) return *why = "the base station's modem is too old for updates: flash it", false;
    if (held_) {
        if (const char* race = link_.raceHold()) {
            endHold(nowMs);
            return *why = race, false;
        }
        if (resume(nowMs)) return true;
    }
    startMs_ = nowMs;
    logCount_ = logNext_ = 0;
    error_ = nullptr;
    failedAt_ = Step::Idle;
    part_ = kMaxParts;
    mode_ = fallbacks_ = misses_ = 0;
    sent_ = resent_ = acks_ = reqs_ = 0;
    heard_ = badCrc_ = sentBefore_ = 0;
    rate_ = 0;
    rateMs_ = rateBytes_ = 0;
    holdUntilMs_ = 0;
    nextAtFallback_ = 0;
    aborted_ = abortOwed_ = false;
    link_.quiet(true);
    link_.updating(true);
    step_ = Step::Idle;
    log(nowMs, "update of %s", manifest_[0].version);
    enter(Step::Check, nowMs);
    return true;
}

// The update the timer waits for, if this package has its part: the timer
// says which pieces it still lacks.
bool Updater::resume(uint32_t nowMs) {
    unsigned k = 0;
    while (k < parts_ && memcmp(raw_[k], heldRaw_, sizeof heldRaw_)) ++k;
    if (k == parts_ || link_.boot() != updateBoot_) {
        endHold(nowMs);
        return false;
    }
    held_ = false;
    part_ = k;
    error_ = nullptr;
    failedAt_ = Step::Idle;
    mode_ = fallbacks_ = misses_ = 0;
    holdUntilMs_ = 0;
    rateMs_ = 0;
    rate_ = 0;
    step_ = Step::Idle;
    enter(Step::Prepare, nowMs);
    log(nowMs, "started again: going on from %lu bytes", (unsigned long)acked());
    return true;
}

// The timer waits no longer: out of update mode, and the link is the page's.
void Updater::endHold(uint32_t nowMs) {
    if (!held_) return;
    held_ = false;
    if (link_.boot() == updateBoot_) tellAbort(nowMs);
    link_.quiet(false);
    link_.updating(false);
}

void Updater::cancel(uint32_t nowMs) {
    if (active()) fail(nowMs, "cancelled");
    else endHold(nowMs);
}

void Updater::enter(Step s, uint32_t nowMs) {
    step_ = s;
    stepMs_ = nowMs;
    asked_ = gone_ = false;
    bootAtStep_ = link_.boot();
}

void Updater::ask(uint8_t cmd, const uint8_t* args, uint8_t n, uint32_t nowMs) {
    link_.command(cmd, args, n, nowMs);
    repliesAtAsk_ = link_.otaReplies();
    askMs_ = nowMs;
    asked_ = true;
    used_ = false;
}

// Beside other sets an answer takes longer than kInfoEveryMs: it is used once
// before the next is asked for.
bool Updater::askInfo(uint32_t nowMs) {
    if (asked_ && fresh() && !used_) return used_ = true;
    if (!asked_ || (nowMs - askMs_ >= kInfoEveryMs && !link_.pendingCommands()))
        ask(gate::kCmdOtaInfo, nullptr, 0, nowMs);
    return fresh();
}

// The link gives a command up after kCmdExpireMs, sooner than a step's own
// deadline: a gap on the air, or the base station's loop held a while, must
// not end the update. The timer takes one it has carried out already as an
// ask for its state.
void Updater::askUntilTaken(uint8_t cmd, const uint8_t* args, uint8_t n, uint32_t nowMs) {
    if (!asked_ || (!link_.pendingCommands() && !fresh())) ask(cmd, args, n, nowMs);
}

// In update mode the timer restarts only when told to. One that did it by
// itself runs its old image: nothing has made it start the new one yet.
bool Updater::timerRestarted(uint32_t nowMs) {
    if (link_.boot() == updateBoot_) return false;
    fail(nowMs, "the timer restarted during the update and runs its old image: start the update again");
    return true;
}

void Updater::tellAbort(uint32_t nowMs) {
    aborted_ = abortOwed_ = true;
    abortBoot_ = link_.boot();
    ask(gate::kCmdOtaAbort, nullptr, 0, nowMs);
}

void Updater::fail(uint32_t nowMs, const char* why, bool hold) {
    if (step_ == Step::Failed) return;
    failedAt_ = step_;
    snprintf(why_, sizeof why_, "%s", why);
    clean(why_);
    error_ = why_;
    log(nowMs, "failed: %s", why_);
    bool inUpdate = link_.otaInfo().updateMode && link_.otaBoot() == link_.boot();
    toSlow(nowMs);
    step_ = Step::Failed;
    failedMs_ = nowMs;
    if (hold && link_.boot() == updateBoot_) {
        held_ = true;
        heldMs_ = nowMs;
        memcpy(heldRaw_, raw_[part_], sizeof heldRaw_);
        log(nowMs, "the timer waits %lu s for a start again", (unsigned long)(kHoldMs / 1000));
        return;
    }
    // A timer in update mode (or on the way) is told to leave it.
    if (!aborted_ && (inUpdate || failedAt_ == Step::Restart || failedAt_ == Step::Prepare ||
                      failedAt_ == Step::Fast || failedAt_ == Step::Send || failedAt_ == Step::Verify))
        tellAbort(nowMs);
    link_.quiet(false);
    link_.updating(false);
}

bool Updater::away(uint32_t nowMs) const {
    const ota::Info& i = link_.otaInfo();
    return (step_ == Step::Restart && (gone_ || i.state == ota::State::Restarting)) ||
           (active() && step_ != Step::Check && step_ != Step::Restart) ||
           // Also after it failed, until it leaves. That it does by itself when it
           // has heard nothing for kIdleMs, or it is off by then.
           (i.updateMode && link_.otaBoot() == link_.boot() &&
            (link_.heardWithin(nowMs, ota::Device::kIdleMs) || nowMs - failedMs_ < ota::Device::kIdleMs));
}

void Updater::toSlow(uint32_t) {
    onAir_ = txBusy_ = waitAck_ = wantReq_ = false;
    queued_ = at_ = 0;
    want_ = air::kModulation;
    // The link polls again once the modem is back on its modulation (tick).
}

void Updater::fallback(uint32_t nowMs) {
    if (next_ != nextAtFallback_) fallbacks_ = 0;   // slow, but it gets there
    nextAtFallback_ = next_;
    ++fallbacks_;
    bool neverHeard = step_ == Step::Fast;
    const air::Modulation& was = kFastModes[mode_];
    toSlow(nowMs);
    if (fallbacks_ > kMaxFallbacks)
        return fail(nowMs, "the fast link keeps failing: bring the base station closer to the timer", true);
    // Twice before the next modulation: when the timer's answer to the switch
    // is lost, it switches alone and is back before the base station goes.
    if (neverHeard && ++misses_ >= kMissesPerMode) {
        misses_ = 0;
        if (++mode_ >= kModes) return fail(nowMs, "no fast link to the timer: bring the base station closer", true);
    }
    log(nowMs, "no answer at SF%u %lu kHz: back to the link's modulation", was.sf, (unsigned long)(was.bwHz / 1000));
    // The timer goes back after ota::kFastSilenceMs without our packets.
    holdUntilMs_ = nowMs + ota::kFastSilenceMs + 500;
    enter(Step::Fast, nowMs);
}

uint32_t Updater::acked() const {
    const ota::Manifest* m = sending();
    if (!m) return 0;
    uint32_t b = (uint32_t)next_ * ota::kPieceBytes;
    return b < m->payloadSize ? b : m->payloadSize;
}

void Updater::check(uint32_t nowMs) {
    bool got = askInfo(nowMs);
    if (!got) {
        if (nowMs - stepMs_ > kCheckMs)
            fail(nowMs, link_.linkUp(nowMs) ? "the timer does not answer update requests (firmware too old?)" : "no link to the timer");
        return;
    }
    const ota::Info& i = link_.otaInfo();
    if (i.updateMode || link_.otaBoot() != link_.boot()) {   // from an update before: it leaves that first
        if (nowMs - startMs_ > kRestartMs) fail(nowMs, "the timer does not leave the update mode of an update before");
        else if (i.updateMode && !link_.pendingCommands()) ask(gate::kCmdOtaAbort, nullptr, 0, nowMs);
        stepMs_ = nowMs;
        return;
    }
    if (i.onTrial) return fail(nowMs, "the timer's image is still on trial: wait until it is kept");
    if (const char* why = link_.raceHold()) return fail(nowMs, why);
    const hw::Power* p = link_.power();
    if (p && !ota::batteryAllows(*p)) return fail(nowMs, "the timer's battery is too low: charge it first");
    if (link_.waiting()) {   // passes still coming in: they go first
        if (nowMs - stepMs_ > kCheckMs) fail(nowMs, "passes are still coming in from the timer");
        return;
    }
    part_ = kMaxParts;
    for (unsigned k = 0; k < parts_; ++k)
        if (manifest_[k].kind == ota::Kind::Delta && !memcmp(manifest_[k].fromId, i.id, ota::kIdBytes)) part_ = k;
    for (unsigned k = 0; k < parts_ && part_ == kMaxParts; ++k)
        if (manifest_[k].kind == ota::Kind::Full) part_ = k;
    char id[2 * ota::kIdBytes + 1];
    hex(i.id, ota::kIdBytes, id);
    if (part_ == kMaxParts) return fail(nowMs, "the package has no part for the image the timer runs");
    if (!memcmp(manifest_[part_].id, i.id, ota::kIdBytes)) return fail(nowMs, "the timer already runs this image");
    memcpy(oldId_, i.id, sizeof oldId_);
    log(nowMs, "timer runs %s; sending %s, %lu bytes", id, manifest_[part_].kind == ota::Kind::Delta ? "a delta" : "the whole image",
        (unsigned long)manifest_[part_].payloadSize);
    total_ = (uint16_t)ota::pieces(manifest_[part_].payloadSize);
    next_ = 0;
    room_ = 0;
    bits_ = 0;
    highest_ = 0;
    enter(Step::Restart, nowMs);
}

void Updater::nextBurst() {
    queued_ = at_ = 0;
    // Only pieces the next ack can tell about: one sent past its bits would
    // be sent again while an earlier piece is still missing.
    uint32_t limit = (uint32_t)next_ + (room_ < ota::kAckBits ? room_ : ota::kAckBits);
    if (limit > total_) limit = total_;
    for (uint32_t i = next_; i < limit && queued_ < kBurst; ++i) {
        uint32_t k = i - next_;
        if (k < ota::kAckBits && (bits_ >> k & 1)) continue;
        queue_[queued_++] = (uint16_t)i;
    }
}

// The timer has every piece: it checks the image.
void Updater::allSent(uint32_t nowMs) {
    if (heard_)
        log(nowMs, "all %lu bytes sent (%lu pieces, %lu again); timer: %lu heard, %lu bad CRC, %lu lost",
            (unsigned long)manifest_[part_].payloadSize, (unsigned long)sent_, (unsigned long)resent_,
            (unsigned long)heard_, (unsigned long)badCrc_, (unsigned long)lost());
    else
        log(nowMs, "all %lu bytes sent (%lu pieces, %lu again)", (unsigned long)manifest_[part_].payloadSize,
            (unsigned long)sent_, (unsigned long)resent_);
    toSlow(nowMs);
    enter(Step::Verify, nowMs);
}

void Updater::sendStep(uint32_t nowMs) {
    if (!onAir_) {   // Fast: the command in the link's modulation first
        if ((int32_t)(nowMs - holdUntilMs_) < 0) return;
        if (!asked_)
            log(nowMs, "fast: SF%u %lu kHz", kFastModes[mode_].sf, (unsigned long)(kFastModes[mode_].bwHz / 1000));
        uint8_t a[ota::kFastArgs];
        ota::fastArgs(kFastModes[mode_], a);
        askUntilTaken(gate::kCmdOtaFast, a, sizeof a, nowMs);
        if (!link_.pendingCommands() && fresh()) {   // the timer took it and answered
            ota::State s = link_.otaInfo().state;
            if (s == ota::State::Failed) return fail(nowMs, errorText(link_.otaInfo().error));
            if (s == ota::State::Verifying || s == ota::State::Done) {   // it has every piece: only its last acks were lost
                next_ = total_;
                return allSent(nowMs);
            }
            onAir_ = true;
            link_.pause(true);
            want_ = kFastModes[mode_];
            switchMs_ = lastAckMs_ = nowMs;
            tries_ = 0;
            waitAck_ = false;
            wantReq_ = true;
            return;
        }
        if (nowMs - stepMs_ > kTakeFastMs) fail(nowMs, "the timer did not take the fast modulation", true);
        return;
    }
    if (!(modemHas_ == want_)) {
        if (nowMs - switchMs_ > kModemMs) fail(nowMs, "the modem did not switch its modulation", true);
        return;
    }
    if (waitAck_ && (int32_t)(nowMs - ackDueMs_) >= 0) {
        waitAck_ = false;
        if (step_ == Step::Fast && tries_ >= kFastTries) return fallback(nowMs);
        wantReq_ = true;
    }
    if (step_ == Step::Fast && nowMs - switchMs_ > kFastMs) return fallback(nowMs);
    if (step_ == Step::Send) {
        if (nowMs - lastAckMs_ > kFallbackMs) return fallback(nowMs);
        if (!waitAck_ && !txBusy_ && !wantReq_ && at_ >= queued_ && (int32_t)(nowMs - reqAtMs_) >= 0) wantReq_ = true;
    }
}

void Updater::tick(uint32_t nowMs) {
    if (timerNo_ != link_.timerNo()) {   // another timer, which may be at its same start
        timerNo_ = link_.timerNo();
        if (active()) fail(nowMs, "the base station follows another timer now");
        endHold(nowMs);
        abortOwed_ = false;
        peekedBoot_ = trialBoot_ = 0;
    }
    if (active() || held_) tookPart_ = true, partMs_ = nowMs;
    // The link polls again once the modem is back on the link's modulation.
    if (!onAir_ && link_.paused() && modemHas_ == want_) link_.pause(false);
    if (!onAir_ && !active() && !(want_ == air::kModulation)) want_ = air::kModulation;
    const ota::Info& i = link_.otaInfo();
    bool up;
    switch (step_) {
    case Step::Check:
        check(nowMs);
        break;
    case Step::Restart:
        // Until the next step: a timer that is found again says hello before it
        // says that it has restarted. One that has not is found where it was.
        if (asked_ && link_.silent() >= kGonePolls) gone_ = true;
        if (link_.boot() != bootAtStep_) {   // it restarted
            if (askInfo(nowMs) && link_.otaBoot() == link_.boot()) {
                if (i.updateMode) {
                    log(nowMs, "timer in update mode");
                    updateBoot_ = link_.boot();
                    enter(Step::Prepare, nowMs);
                } else {
                    return fail(nowMs, "the timer restarted, but not into update mode");
                }
            }
        } else if (fresh() && link_.otaBoot() == bootAtStep_ && i.state == ota::State::Failed) {
            return fail(nowMs, errorText(i.error));
        } else {
            if (!link_.pendingCommands() && fresh() && i.state == ota::State::Idle) asked_ = false;   // not taken yet
            askUntilTaken(gate::kCmdOtaBegin, raw_[part_], (uint8_t)ota::kManifestBytes, nowMs);
        }
        if (nowMs - stepMs_ > kRestartMs) fail(nowMs, "the timer did not restart into update mode");
        break;
    case Step::Prepare:
        if (timerRestarted(nowMs)) return;
        if (askInfo(nowMs)) {
            if (i.state == ota::State::Failed) return fail(nowMs, errorText(i.error));
            if (i.state == ota::State::Ready)
                log(nowMs, "timer ready: slot erased%s", manifest_[part_].kind == ota::Kind::Delta ? ", its image checked" : "");
            if (i.state != ota::State::Preparing) return enter(Step::Fast, nowMs);   // further on when started again
        }
        if (nowMs - stepMs_ > kPrepareMs) fail(nowMs, "the timer took too long to prepare", true);
        break;
    case Step::Fast:
    case Step::Send:
        if (timerRestarted(nowMs)) return;
        sendStep(nowMs);
        break;
    case Step::Verify:
        if (!(modemHas_ == want_) || link_.paused()) {   // back on the link's modulation first
            if (nowMs - stepMs_ > kVerifyMs) fail(nowMs, "the modem did not switch its modulation", true);
            break;
        }
        if (timerRestarted(nowMs)) return;
        if (askInfo(nowMs)) {
            if (i.state == ota::State::Failed) return fail(nowMs, errorText(i.error));
            if (i.state == ota::State::Done) {
                log(nowMs, "timer checked the new image: hash and image good");
                link_.quiet(false);
                return enter(Step::Reboot, nowMs);
            }
        }
        if (nowMs - stepMs_ > kVerifyMs) fail(nowMs, "the timer did not finish checking the image", true);
        break;
    case Step::Reboot:
        if (link_.boot() != bootAtStep_) {
            if (askInfo(nowMs) && link_.otaBoot() == link_.boot()) {
                if (i.updateMode) return fail(nowMs, "the timer came back in update mode");
                if (memcmp(i.id, manifest_[part_].id, ota::kIdBytes))
                    return fail(nowMs, "the timer went back to its old image");
                log(nowMs, "timer runs the new image, on trial");
                return enter(Step::Confirm, nowMs);
            }
        } else if (fresh() && i.state == ota::State::Failed) {
            return fail(nowMs, errorText(i.error));
        } else {
            askUntilTaken(gate::kCmdOtaCommit, nullptr, 0, nowMs);
        }
        if (nowMs - stepMs_ > kBootMs) fail(nowMs, "the timer did not come back with the new image");
        break;
    case Step::Confirm:
        if (link_.boot() != bootAtStep_) return fail(nowMs, "the new image restarted before it was kept");
        if (nowMs - stepMs_ < kSettleMs) break;
        up = link_.linkUp(nowMs);
        if (up) askUntilTaken(gate::kCmdOtaConfirm, nullptr, 0, nowMs);
        if (up && askInfo(nowMs) && link_.otaBoot() == link_.boot() && (i.confirmed || !i.onTrial)) {
            log(nowMs, "new image kept: update done");
            step_ = Step::Done;
            link_.quiet(false);
            link_.updating(false);
            break;
        }
        if (nowMs - stepMs_ > kSettleMs + kConfirmMs) fail(nowMs, "the timer did not keep the new image");
        break;
    default:
        break;
    }
    if (active()) return;
    if (held_) {
        if (link_.raceHold()) {
            log(nowMs, "a race starts: the timer waits no longer");
            endHold(nowMs);
        } else if (link_.boot() != updateBoot_ || nowMs - heldMs_ > kHoldMs) endHold(nowMs);
        else if (link_.linkUp(nowMs) && !link_.pendingCommands() && nowMs - askMs_ >= kHoldAskMs)
            ask(gate::kCmdOtaInfo, nullptr, 0, nowMs);
    } else if (abortOwed_) {
        // The abort may have been lost with the link (a command expires
        // after kCmdExpireMs): told again until the timer starts anew or
        // answers out of update mode.
        if (link_.boot() != abortBoot_ || (fresh() && link_.otaBoot() == link_.boot() && !i.updateMode))
            abortOwed_ = false;
        else if (link_.linkUp(nowMs) && !link_.pendingCommands() && nowMs - askMs_ >= kAbortAgainMs)
            ask(gate::kCmdOtaAbort, nullptr, 0, nowMs);
    } else if (link_.otaKnown() && i.updateMode) {
        // This base station restarted during an update: the timer would wait
        // for it until its own time limit, and time nothing.
        log(nowMs, "timer in update mode from before: told to leave it");
        tellAbort(nowMs);
    } else {
        keepTrial(nowMs);
        peekTimer(nowMs);
    }
}

// What the timer runs, for the page: asked as soon as the link is up after a
// timer start, so it is known before anyone asks, and again while no answer
// comes (a lost ask or reply). A timer too old to answer stays unknown.
void Updater::peekTimer(uint32_t nowMs) {
    if (link_.otaBoot() == link_.boot() || !link_.linkUp(nowMs) || link_.pendingCommands()) return;
    if (peekedBoot_ != link_.boot()) peekedBoot_ = link_.boot(), peeks_ = 0;
    else if (peeks_ >= kPeekTries || nowMs - peekMs_ < kPeekAgainMs) return;
    link_.command(gate::kCmdOtaInfo, nullptr, 0, nowMs);
    peekMs_ = nowMs;
    ++peeks_;
}

// A timer on a trial image outside an update (one that stopped in its last
// step, or a base station that restarted meanwhile) is kept by nothing and
// would go back to its old image at its next restart. An image that has
// answered over the link for kSettleMs works, so it is kept, as the confirm
// step would, and asked again until the timer says so.
void Updater::keepTrial(uint32_t nowMs) {
    const ota::Info& i = link_.otaInfo();
    if (link_.otaBoot() != link_.boot() || !i.onTrial || i.updateMode) return;
    if (trialBoot_ != link_.boot()) trialBoot_ = link_.boot(), trialSinceMs_ = nowMs, trialAskMs_ = nowMs - kAbortAgainMs;
    if (nowMs - trialSinceMs_ < kSettleMs || !link_.linkUp(nowMs) || link_.pendingCommands() || nowMs - trialAskMs_ < kAbortAgainMs)
        return;
    if (trialAskMs_ == trialSinceMs_ - kAbortAgainMs) log(nowMs, "timer still on trial: keeping its image");
    link_.command(gate::kCmdOtaConfirm, nullptr, 0, nowMs);
    link_.command(gate::kCmdOtaInfo, nullptr, 0, nowMs);
    trialAskMs_ = nowMs;
}

size_t Updater::poll(uint32_t nowMs, uint8_t* out, size_t cap) {
    if (!onAir_ || txBusy_ || waitAck_ || !(modemHas_ == want_)) return 0;
    size_t n = 0;
    if (wantReq_) {
        n = ota::encodeAckReq(gate::kDefaultNet, link_.boot(), seq_++, out, cap);
        wantReq_ = false;
        ++reqs_;
        if (step_ == Step::Fast) ++tries_;
        lastWantsAck_ = true;
    } else if (step_ == Step::Send && at_ < queued_) {
        uint16_t piece = queue_[at_++];
        const ota::Manifest& m = manifest_[part_];
        uint8_t bytes[ota::kPieceBytes];
        size_t len = ota::pieceBytes(m.payloadSize, piece);
        if (!store_->read(offset_[part_] + (uint32_t)piece * ota::kPieceBytes, bytes, len)) {
            fail(nowMs, "the base station could not read the package");
            return 0;
        }
        ota::Data d;
        d.net = gate::kDefaultNet;
        d.boot = link_.boot();
        d.piece = piece;
        // A paired timer takes no piece's word for it (seal.h): asked next.
        d.ackNow = at_ == queued_ && !link_.paired();
        wantReq_ = at_ == queued_ && link_.paired();
        d.len = (uint8_t)len;
        d.bytes = bytes;
        n = ota::encodeData(d, seq_++, out, cap);
        ++sent_;
        if (piece < highest_) ++resent_;
        else highest_ = piece + 1u;
        lastWantsAck_ = d.ackNow;
    }
    n = link_.close(out, n, cap);
    if (n) txBusy_ = true;
    return n;
}

void Updater::sendDone(bool ok, uint32_t nowMs) {
    (void)ok;   // a packet the modem could not send counts as lost
    if (!txBusy_) return;
    txBusy_ = false;
    if (lastWantsAck_) {
        waitAck_ = true;
        ackDueMs_ = nowMs + air::airtimeUs(want_, lorapkt::kHeader + ota::kAckBody + seal::kTagBytes) / 1000 + 1 + kAckTurnMs;
    }
}

bool Updater::received(const uint8_t* data, size_t n, uint32_t nowMs) {
    // The type stands open in a sealed packet too; the rest is the link's.
    if (n < lorapkt::kHeader || data[2] != lorapkt::kTypeOtaAck) return false;
    uint8_t plain[sx::kMaxPayload];
    size_t m;
    lorapkt::Packet pkt;
    ota::Ack a;
    if (!link_.open(data, n, plain, &m) || !lorapkt::decode(plain, m, pkt)) return false;
    if (!ota::decodeAck(pkt, a) || a.net != gate::kDefaultNet || a.boot != link_.boot() || !onAir_) return true;
    link_.heardUpdate(nowMs);
    if (acks_) {   // the timer's counts since its last ack (a few dozen at most: no wrap)
        heard_ += (uint8_t)(a.heard - lastHeard_);
        badCrc_ += (uint8_t)(a.badCrc - lastBadCrc_);
    } else {
        sentBefore_ = sent_;   // what the first ack's counts already cover
    }
    lastHeard_ = a.heard;
    lastBadCrc_ = a.badCrc;
    ++acks_;
    lastAckMs_ = nowMs;
    waitAck_ = false;
    if (a.state == ota::State::Failed) {
        fail(nowMs, errorText(a.error));
        return true;
    }
    next_ = a.next;
    room_ = a.room;
    bits_ = a.bits;
    if (step_ == Step::Fast) {
        log(nowMs, "fast link up");
        misses_ = 0;
        enter(Step::Send, nowMs);
    }
    if (step_ != Step::Send) return true;
    uint32_t bytes = acked();
    if (!rateMs_) {
        rateMs_ = nowMs;
        rateBytes_ = bytes;
    } else if (nowMs - rateMs_ >= 1000) {
        float r = (bytes - rateBytes_) * 1000.0f / (nowMs - rateMs_);
        rate_ = rate_ > 0 ? 0.6f * rate_ + 0.4f * r : r;
        rateMs_ = nowMs;
        rateBytes_ = bytes;
    }
    if (next_ >= total_) {
        allSent(nowMs);
        return true;
    }
    nextBurst();
    if (!queued_) reqAtMs_ = nowMs + kRoomWaitMs;   // no room: the timer is writing
    return true;
}

int Updater::api(const char* method, const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len) {
    *len = 0;
    if (!strcmp(method, "POST")) {
        char action[12];
        if (!formText(form, "action", action, sizeof action))
            return reply(400, "{\"ok\":false,\"error\":\"need action\"}", out, cap, len);
        const char* why = nullptr;
        if (!strcmp(action, "start")) {
            if (!start(nowMs, &why)) {
                char text[160];
                snprintf(text, sizeof text, "{\"ok\":false,\"error\":\"%s\"}", why);
                return reply(400, text, out, cap, len);
            }
        } else if (!strcmp(action, "cancel")) {
            cancel(nowMs);
        } else {
            return reply(400, "{\"ok\":false,\"error\":\"action must be start or cancel\"}", out, cap, len);
        }
        return reply(200, "{\"ok\":true}", out, cap, len);
    }
    Json j{out, cap};
    char id[2 * ota::kIdBytes + 1], from[2 * ota::kIdBytes + 1];
    j.add("{\"package\":");
    if (store_) {
        hex(manifest_[0].id, ota::kIdBytes, id);
        char version[ota::kVersionBytes + 1];
        snprintf(version, sizeof version, "%s", manifest_[0].version);
        clean(version);
        j.add("{\"version\":\"%s\",\"id\":\"%s\",\"bytes\":%lu,\"parts\":[", version, id, (unsigned long)store_->size());
        for (unsigned k = 0; k < parts_; ++k) {
            const ota::Manifest& m = manifest_[k];
            hex(m.fromId, ota::kIdBytes, from);
            if (m.kind == ota::Kind::Delta)
                j.add("%s{\"kind\":\"delta\",\"from\":\"%s\",\"bytes\":%lu}", k ? "," : "", from, (unsigned long)m.payloadSize);
            else
                j.add("%s{\"kind\":\"full\",\"bytes\":%lu}", k ? "," : "", (unsigned long)m.payloadSize);
        }
        j.add("]},");
    } else {
        j.add("null,");
    }
    if (link_.timerId()) j.add("\"timer_id\":\"%08lX\",", (unsigned long)link_.timerId());
    else j.add("\"timer_id\":null,");
    j.add("\"timer\":");
    if (link_.otaKnown()) {
        const ota::Info& i = link_.otaInfo();
        hex(i.id, ota::kIdBytes, id);
        char version[ota::kInfoVersion + 1];
        snprintf(version, sizeof version, "%s", i.version);
        clean(version);
        j.add("{\"id\":\"%s\",\"version\":\"%s\",\"update_mode\":%s,\"on_trial\":%s,\"protocol\":%u,\"state\":\"%s\",\"error\":\"%s\"},", id,
              version, i.updateMode ? "true" : "false", i.onTrial ? "true" : "false", (unsigned)i.protocol, ota::name(i.state), ota::name(i.error));
    } else {
        j.add("null,");
    }
    j.add("\"link\":%s,\"modem_ok\":%s,\"protocol\":%u,", link_.linkUp(nowMs) ? "true" : "false", modemOk() ? "true" : "false",
          (unsigned)gate::kProtocol);
    j.add("\"step\":\"%s\",\"active\":%s,\"resumable\":%s,\"error\":", stepName(step_), active() ? "true" : "false",
          held_ ? "true" : "false");
    if (error_) j.add("\"%s\",", error_);
    else j.add("null,");
    // Each step: pending, active, done or failed.
    static const Step kSteps[] = {Step::Check, Step::Restart, Step::Prepare, Step::Fast,
                                  Step::Send,  Step::Verify,  Step::Reboot,  Step::Confirm};
    Step at = step_ == Step::Failed ? failedAt_ : step_;
    j.add("\"steps\":[");
    for (unsigned k = 0; k < sizeof kSteps / sizeof kSteps[0]; ++k) {
        const char* s = "pending";
        if (step_ == Step::Done || (at != Step::Idle && (uint8_t)kSteps[k] < (uint8_t)at)) s = "done";
        else if (kSteps[k] == at && step_ == Step::Failed) s = "failed";
        else if (kSteps[k] == at && active()) s = "active";
        j.add("%s{\"name\":\"%s\",\"state\":\"%s\"}", k ? "," : "", stepName(kSteps[k]), s);
    }
    j.add("],\"elapsed_ms\":%lu,", (unsigned long)(step_ == Step::Idle ? 0 : nowMs - startMs_));
    const ota::Manifest* m = sending();
    if (m) {
        uint32_t done = acked();
        j.add("\"send\":{\"part\":\"%s\",\"bytes\":%lu,\"total\":%lu,\"rate\":%lu,", m->kind == ota::Kind::Delta ? "delta" : "full",
              (unsigned long)done, (unsigned long)m->payloadSize, (unsigned long)rate_);
        if (step_ == Step::Send && rate_ > 1) j.add("\"eta_s\":%lu,", (unsigned long)((m->payloadSize - done) / rate_ + 1));
        else j.add("\"eta_s\":null,");
        const air::Modulation& f = kFastModes[mode_ < kModes ? mode_ : kModes - 1];
        j.add("\"sf\":%u,\"bw_khz\":%lu,\"pieces\":%lu,\"again\":%lu,\"acks\":%lu,\"asks\":%lu,\"fallbacks\":%u,", f.sf,
              (unsigned long)(f.bwHz / 1000), (unsigned long)sent_, (unsigned long)resent_, (unsigned long)acks_,
              (unsigned long)reqs_, fallbacks_);
        if (heard_)
            j.add("\"heard\":%lu,\"bad_crc\":%lu,\"lost\":%lu},", (unsigned long)heard_, (unsigned long)badCrc_,
                  (unsigned long)lost());
        else j.add("\"heard\":null,\"bad_crc\":null,\"lost\":null},");
    } else {
        j.add("\"send\":null,");
    }
    j.add("\"log\":[");
    for (unsigned k = 0; k < logCount_; ++k)
        j.add("%s\"%s\"", k ? "," : "", log_[(logNext_ + kLogLines - logCount_ + k) % kLogLines]);
    j.add("]}");
    if (j.full) return reply(500, "{\"ok\":false,\"error\":\"answer too long\"}", out, cap, len);
    *len = j.n;
    return 200;
}

}  // namespace base
