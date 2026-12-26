// What the page asks for: /api/state, /api/cmd, the saved laps and passes, and
// the texts in them.
#include "base_link.h"

#include <stdio.h>
#include <string.h>

#include <algorithm>

#include "../../firmware/src/detect_json.h"
#include "../../firmware/src/lap_json.h"
#include "../../firmware/src/mode_json.h"
#include "../../firmware/src/power_logic.h"
#include "../../firmware/src/race_json.h"
#include "../../firmware/src/saving_logic.h"

namespace base {

int reply(int status, const char* text, char* out, size_t cap, size_t* len) {
    TextOut j{out, cap};
    j.add("%s", text);
    *len = j.length();
    return j.full ? 500 : status;
}

int error(const char* why, char* out, size_t cap, size_t* len) {
    TextOut j{out, cap};
    j.add("{\"ok\":false,\"error\":\"%s\"}", why);
    *len = j.length();
    return j.full ? 500 : 400;
}

namespace {
// A command from the page, by what it does.
const char* pageCommand(unsigned c) {
    switch (c) {
    case gate::kCmdRaceStart: return "the race start";
    case gate::kCmdRaceStop: return "the race stop";
    case gate::kCmdPower: return "the power settings";
    case gate::kCmdPowerOff: return "turning off";
    case gate::kCmdSaving: return "the power saving settings";
    case gate::kCmdRaceFormat: return "the race format";
    case gate::kCmdRaceClear: return "forgetting the rounds";
    case gate::kCmdDetect: return "the pass detection settings";
    case gate::kCmdCalibrate: return "the calibration step";
    case gate::kCmdRestart: return "the restart";
    case gate::kCmdFind: return "the search for a channel";
    case gate::kCmdListen: return "listening for who flies";
    case gate::kCmdUnpair: return "forgetting the pair";
    case gate::kCmdOwner: return "the owner's name";
    case gate::kCmdClearSaved: return "forgetting the saved laps";
    default: return "a command";
    }
}

// What the page calls it.
void nameOf(unsigned kind, char* out, size_t cap) {
    if (kind > gate::kCmdLast) snprintf(out, cap, "the change of seat %u", kind - gate::kCmdLast);
    else snprintf(out, cap, "%s", pageCommand(kind));
}

}  // namespace

// cmd.error's text for the command that failed last, or empty.
void Link::addError(char* out, size_t cap) const {
    unsigned kind = 0;
    for (unsigned k = 1; k < sizeof failed_ / sizeof failed_[0]; ++k)
        if (failed_[k].order > failed_[kind].order) kind = k;
    out[0] = 0;
    if (!failed_[kind].order) return;
    char what[40];
    nameOf(kind, what, sizeof what);
    if (failed_[kind].why == gate::Refusal::None) snprintf(out, cap, "the timer did not confirm %s", what);
    else snprintf(out, cap, "the timer refused %s: %s", what, gate::refusalText(failed_[kind].why));
}

int Link::api(const char* method, const char* path, const char* form, uint32_t nowMs, char* out, size_t cap,
              size_t* len) {
    nowMs = latest(nowMs);
    *len = 0;
    if (!strcmp(path, "/api/state") && !strcmp(method, "GET")) return state(form, nowMs, out, cap, len);
    if (!strcmp(path, "/api/cmd") && !strcmp(method, "POST")) return cmd(form, nowMs, out, cap, len);
    if (!strcmp(path, "/api/laps"))
        return strcmp(method, "POST") ? savedLaps(form, out, cap, len) : clearSaved(form, nowMs, out, cap, len);
    if (!strcmp(path, "/api/modes") && !strcmp(method, "GET")) return savedModes(form, out, cap, len);
    if (!strcmp(path, "/api/time")) return wall_.api(method, form, run_, upMs_, out, cap, len);
    return reply(404, "{\"ok\":false,\"error\":\"no such API\"}", out, cap, len);
}

// As the timer's own answer (firmware/src/lap_json.h), of the copy here.
// {gap: true} between two laps: some the timer had there are not here.
// all: it has everything the timer said it has; false also when that is not known.
int Link::savedLaps(const char* form, char* out, size_t cap, size_t* len) {
    const uint16_t area = savedArea();
    const bool works = copy_ && copy_->works();
    const laps::Place newest = works ? copy_->newest(area) : 0;
    const bool all = works && area && givesSaved_ && savedRead_ && !savedNew_ && !savedMissing_ && copy_->whole(area) &&
                     (newest || savedAt_ == 0xFF);
    TextOut j{out, cap};
    j.add("{");
    timerId(j);
    j.add("\"saved\":{\"works\":%s,\"laps\":%u,\"all\":%s,\"clearing\":%s,\"area\":%u,\"newest\":%lu}", works ? "true" : "false",
          works ? copy_->laps(area) : 0, all ? "true" : "false", savedClearing() ? "true" : "false", area, (unsigned long)newest);
    long before;
    if (formInt(form, "before", &before)) {
        LapCopy::Lap lap[kSavedPerAnswer];
        const int n = works && before >= 0 ? copy_->read(area, (laps::Place)before, lap, kSavedPerAnswer) : 0;
        if (n < 0) return reply(500, "{\"ok\":false,\"error\":\"the saved laps could not be read\"}", out, cap, len);
        j.add(",\"laps\":[");
        for (int i = 0; i < n; ++i) {
            char text[lapjson::kPartCap];
            lapjson::record(lap[i].at, lap[i].r, text, sizeof text);
            const laps::Place above = i ? lap[i - 1].at : (laps::Place)before;
            if (above && !copy_->joined(area, above, lap[i].at)) j.add("%s{\"gap\":true}", i ? "," : "");
            j.add("%s%s", j.out[j.n - 1] == '[' ? "" : ",", text);
        }
        j.add("],\"more\":%s", n == (int)kSavedPerAnswer ? "true" : "false");
    }
    j.add("}");
    if (j.full) return reply(500, "{\"ok\":false,\"error\":\"answer too long\"}", out, cap, len);
    *len = j.n;
    return 200;
}

// As the timer's own answer (firmware/src/mode_json.h), of the copy here.
int Link::savedModes(const char* form, char* out, size_t cap, size_t* len) {
    struct Copy : modejson::Log {
        LapCopy* copy;
        uint16_t area;
        int read(laps::Place before, laps::Placed* o, unsigned n) override { return copy->read(area, before, o, n); }
        bool joined(laps::Place a, laps::Place b) override { return copy->joined(area, a, b); }
        bool all(void (*f)(void*, laps::Place, const laps::Record&), void* me) override { return copy->all(area, f, me); }
    } log;
    log.copy = modes_.copy;
    const bool works = modes_.copy && modes_.copy->works();
    log.area = works ? modes_.copy->areaOf(timerId_, modes_.area) : 0;
    char id[32];
    TextOut whose{id, sizeof id};
    timerId(whose);
    modejson::Head head;
    head.whose = id;
    if (works) {
        head.newest = modes_.copy->newest(log.area);
        head.all = log.area && modes_.gives && modes_.read && !modes_.changed && !modes_.missing && modes_.copy->whole(log.area);
        head.seen = modes_.seen;
        head.start = modes_.seenBoot;
        head.seenMs = modes_.seenMs;
    }
    struct To : modejson::Out {
        TextOut j;
        To(char* o, size_t c) : j{o, c} {}
        void add(const char* text) override { j.add("%s", text); }
    } to(out, cap);
    long before;
    if (!formInt(form, "before", &before)) before = -1;
    if (!modejson::answer(works ? &log : nullptr, head, before, to) || to.j.full)
        return reply(500, "{\"ok\":false,\"error\":\"the log could not be read\"}", out, cap, len);
    *len = to.j.n;
    return 200;
}

int Link::clearSaved(const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len) {
    long to;
    long area;
    if (!formInt(form, "clear", &to) || to < 1 || !formInt(form, "area", &area)) return error("need clear=<newest>&area=<area>", out, cap, len);
    if (updating_) return error("the timer's firmware is being updated", out, cap, len);
    if (guest_.on) return error(kGuestThere, out, cap, len);
    if (visits()) return error(kOwners, out, cap, len);
    // The timer has them too, and would give them again.
    if (!linkUp(nowMs) || !haveStatus_) return error("the timer does not answer, and it has them too", out, cap, len);
    if (!givesSaved_) return error("the timer saves no laps", out, cap, len);
    if (roundOn() || lapRFRace_) return error("a round is staged or runs: stop it first", out, cap, len);
    if (copy_ && copy_->works() && !savedArea_) return error("the timer's laps are not read yet: try again in a minute", out, cap, len);
    if (area != savedArea_) return error("the timer has begun its saved laps anew: look at them again first", out, cap, len);
    if (!copy_ || (laps::Place)to > copy_->newest(savedArea_)) return error("clear=<newest> is newer than any here", out, cap, len);
    if (!sendClear((laps::Place)to, nowMs)) return error("too many commands waiting", out, cap, len);
    clearTo_ = (laps::Place)to;
    return reply(200, "{\"ok\":true}", out, cap, len);
}

int Link::cmd(const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len) {
    char name[12];
    if (!formText(form, "cmd", name, sizeof name)) return error("need cmd", out, cap, len);
    if (updating_) return error("the timer's firmware is being updated", out, cap, len);
    if (guest_.on) return error(kGuestThere, out, cap, len);
    if (visits()) {   // as gate::forGuests, which the timer goes by
        bool may = false;
        for (const char* k : {"start", "stop", "format", "slot", "find", "listen"}) may |= !strcmp(name, k);
        if (!may) return error(kOwners, out, cap, len);
    }
    bool ok;
    if (!strcmp(name, "start")) {
        long delay = -1, final = 0, laps = 0;
        if (formInt(form, "delay", &delay) && (delay < 0 || delay > (long)racelogic::kMaxDelayMs))
            return error("delay must be 0-60000 ms", out, cap, len);
        formInt(form, "final", &final);
        if (final && (!formInt(form, "laps", &laps) || laps < 1 || laps > 50))
            return error("a final needs laps 1-50", out, cap, len);
        if (final && !raceFormat()) return error("the timer runs no finals (older firmware)", out, cap, len);
        if (lapRFRace_) return error("a LapRF client (LiveTime) runs a race", out, cap, len);
        uint32_t left;
        if (const char* why = racejson::startBy(form, timerMs_ + (nowMs - timerAtMs_), &left))
            return error(why, out, cap, len);
        if (left != racejson::kNoLimit) {
            if (!haveStatus_) return error(racejson::kOtherClock, out, cap, len);
            // Sent only while it still arrives in time: a poll is on the air
            // no longer than the longest reply.
            uint32_t airMs = replyWaitMs_ - kReplyTurnMs;
            if (left < airMs) return error(racejson::kTooLate, out, cap, len);
            left -= airMs;
        }
        // Always an explicit delay, which every timer takes: the format's
        // random one, or the default format's from an older timer.
        if (delay < 0) delay = racelogic::delayFor(raceFormat() ? *raceFormat() : racelogic::Format(), random());
        uint8_t a[3] = {(uint8_t)delay, (uint8_t)(delay >> 8), (uint8_t)laps};
        ok = command(gate::kCmdRaceStart, a, final ? 3 : 2, nowMs, true, left);
    } else if (!strcmp(name, "format")) {
        if (!raceFormat()) return error("the timer's race format is not known yet", out, cap, len);
        if (roundOn()) return error("a round is staged or runs: stop it first", out, cap, len);
        racelogic::Format f = format_;
        if (const char* why = racejson::fromForm(form, f)) return error(why, out, cap, len);
        uint8_t a[gate::kRaceFormatArgs];
        gate::raceFormatArgs(f, a);
        ok = command(gate::kCmdRaceFormat, a, sizeof a, nowMs, true);
    } else if (!strcmp(name, "session")) {
        if (!haveRace_) return error("the timer keeps no session (older firmware)", out, cap, len);
        if (roundOn()) return error("a round is staged or runs: stop it first", out, cap, len);
        ok = command(gate::kCmdRaceClear, nullptr, 0, nowMs, true);
    } else if (!strcmp(name, "restart")) {
        if (const char* why = raceHold()) return error(why, out, cap, len);
        // It would confirm the command and do nothing.
        if (haveStatus_ && !resting_.known) return error("the timer cannot be restarted from here (older firmware)", out, cap, len);
        ok = command(gate::kCmdRestart, nullptr, 0, nowMs, true);
    } else if (!strcmp(name, "stop")) {
        uint32_t s = 0;
        bool named = racejson::stopStart(form, &s);
        uint8_t a[4] = {(uint8_t)s, (uint8_t)(s >> 8), (uint8_t)(s >> 16), (uint8_t)(s >> 24)};
        ok = command(gate::kCmdRaceStop, a, named ? 4 : 0, nowMs, true);   // the timer knows which round runs
    } else if (!strcmp(name, "slot")) {
        long seat, on, mhz, t, g = 255;
        if (!formInt(form, "seat", &seat) || !formInt(form, "on", &on) || !formInt(form, "mhz", &mhz) ||
            !formInt(form, "t", &t))
            return error("need seat, on, mhz and t", out, cap, len);
        if (formInt(form, "g", &g) && (g < 0 || g > 89)) return error("gain must be 0-89", out, cap, len);
        if (seat < 0 || seat >= (long)gate::kSeats || on < 0 || on > 1 || t < 0 || t > 4096 || mhz < 0 ||
            mhz > 0x7FFF)
            return error("value out of range", out, cap, len);
        if (on && (mhz < 5180 || mhz > 5917)) return error("frequency must be 5180-5917 MHz", out, cap, len);
        uint8_t a[7] = {(uint8_t)seat, (uint8_t)on, (uint8_t)mhz, (uint8_t)(mhz >> 8),
                        (uint8_t)t,    (uint8_t)(t >> 8), (uint8_t)g};
        ok = command(gate::kCmdSetSlot, a, sizeof a, nowMs, true);
    } else if (!strcmp(name, "power")) {
        // What is left out stays as the timer last said.
        long charge, maxMa, fullMv;
        bool c = formInt(form, "charge", &charge), m = formInt(form, "max_ma", &maxMa),
             f = formInt(form, "full_mv", &fullMv);
        bool known = haveStatus_ && havePower_;
        if (!known && !(c && m && f)) return error("need charge, max_ma and full_mv", out, cap, len);
        hw::PowerSettings ps = known ? power_.settings : hw::PowerSettings();
        if (c) ps.charge = charge != 0;
        if (m) ps.maxMa = (uint16_t)(maxMa < 0 ? 0 : maxMa > 65535 ? 65535 : maxMa);
        if (f) ps.fullMv = (uint16_t)(fullMv < 0 ? 0 : fullMv > 65535 ? 65535 : fullMv);
        ps = powerlogic::stepped(ps);
        if (!powerlogic::valid(ps)) return error(powerlogic::kSettingsRange, out, cap, len);
        uint8_t a[gate::kPowerArgs];
        gate::powerArgs(ps, a);
        ok = command(gate::kCmdPower, a, sizeof a, nowMs, true);
    } else if (!strcmp(name, "saving")) {
        // What is left out stays as the timer last said.
        long rest, restMin, looks, ethOff, gpsSleep;
        bool r = formInt(form, "rest", &rest), m = formInt(form, "rest_min", &restMin),
             l = formInt(form, "looks_per_s", &looks), e = formInt(form, "eth_off", &ethOff),
             g = formInt(form, "gps_sleep", &gpsSleep);
        bool known = haveStatus_ && haveSaving_;
        if (!known && !(r && m && l && e && g))
            return error("need rest, rest_min, looks_per_s, eth_off and gps_sleep", out, cap, len);
        hw::SavingSettings v = known ? saving_ : hw::SavingSettings();
        if (r) v.rest = rest != 0;
        if (m) v.restMin = (uint16_t)(restMin < 0 ? 0 : restMin > 65535 ? 65535 : restMin);
        if (l) v.looksPerS = (uint8_t)(looks < 0 ? 0 : looks > 255 ? 255 : looks);
        if (e) v.ethOff = ethOff != 0;
        if (g) v.gpsSleep = gpsSleep != 0;
        if (!saving::valid(v)) return error(saving::kRange, out, cap, len);
        uint8_t a[gate::kSavingArgs];
        gate::savingArgs(v, a);
        ok = command(gate::kCmdSaving, a, sizeof a, nowMs, true);
    } else if (!strcmp(name, "detect") || !strcmp(name, "calibrate")) {
        if (!haveStatus_ || !detectRead_)
            return error("the timer's pass detection is not known yet (or older firmware)", out, cap, len);
        detect::Change change;
        bool settings = !strcmp(name, "detect");
        const char* why = settings ? detectjson::changeFromForm(form, &change)
                                   // The timer knows whether its mode has one: a change may be on its way.
                                   : detectjson::calibrationFromForm(form, detect::Mode::Tuned, seatsOn_, &change);
        if (why) return error(why, out, cap, len);
        if (change.notInRace()) {   // as the timer refuses it
            if (lapRFRace_) return error("LiveTime runs a race: stop it first", out, cap, len);
            if (roundOn()) return error("a round is staged or runs: stop it first", out, cap, len);
        }
        if (settings) {
            uint8_t a[gate::kDetectArgs];
            gate::detectArgs(change, a);
            ok = command(gate::kCmdDetect, a, sizeof a, nowMs, true);
        } else {
            uint8_t a[gate::kCalibrateArgs];
            gate::calibrateArgs(change, a);
            ok = command(gate::kCmdCalibrate, a, sizeof a, nowMs, true);
        }
    } else if (!strcmp(name, "find")) {
        bool on;
        if (const char* why = find::fromForm(form, &on)) return error(why, out, cap, len);
        if (!haveStatus_ || !detectRead_) return error("the timer does not look for channels (older firmware)", out, cap, len);
        if (on && lapRFRace_) return error("LiveTime runs a race: stop it first", out, cap, len);
        if (on && roundOn()) return error("a round is staged or runs: stop it first", out, cap, len);
        uint8_t a = on;
        ok = command(gate::kCmdFind, &a, 1, nowMs, true);
        if (ok) {
            findEnded();
            followFind_ = on;
            if (on) find_.state = find::State::Searching, find_.left = (uint8_t)(find::kSearchUs / 1000000);
        }
    } else if (!strcmp(name, "listen")) {
        bool on;
        if (const char* why = find::fromForm(form, &on)) return error(why, out, cap, len);
        if (!listens_) return error("the timer cannot listen for who flies (not heard yet, or older firmware)", out, cap, len);
        uint8_t a = on;
        ok = command(gate::kCmdListen, &a, 1, nowMs, true);
    } else if (!strcmp(name, "poweroff")) {
        if (!haveStatus_ || !havePower_ || power_.source != hw::Source::Battery)
            return error("not on battery", out, cap, len);
        ok = command(gate::kCmdPowerOff, nullptr, 0, nowMs, true);
    } else {
        return error("unknown cmd", out, cap, len);
    }
    if (!ok) return error("too many commands waiting", out, cap, len);
    return reply(200, "{\"ok\":true}", out, cap, len);
}

// For more than one document: when it answered last, and each way the polls
// the timer missed and the replies that never came back.
void Link::age(TextOut& j, uint32_t nowMs) const {
    if (replies_) j.add("\"age\":%lu,", (unsigned long)(nowMs - lastReplyMs_));
    else j.add("\"age\":null,");
}

void Link::toTimer(TextOut& j) const {
    unsigned long sent = 0, heard = 0;
    for (unsigned i = 0; i < dirCount_; ++i) sent += dir_[i].sent, heard += dir_[i].heard;
    j.add("\"to_timer\":{");
    if (sent) j.add("\"loss\":%lu,", (sent - heard) * 100 / sent);
    else j.add("\"loss\":null,");
    if (haveStatus_) j.add("\"rssi\":%d,", upRssi_);
    else j.add("\"rssi\":null,");
    if (haveUpSnr_) j.add("\"snr\":%.1f}", (double)upSnr_);
    else j.add("\"snr\":null}");
}

void Link::fromTimer(TextOut& j) const {
    unsigned long heard = 0, back = 0;
    for (unsigned i = 0; i < dirCount_; ++i) heard += dir_[i].heard, back += dir_[i].replies;
    if (heard) j.add("\"loss\":%lu,", (heard - back) * 100 / heard);
    else j.add("\"loss\":null,");
    if (replies_) j.add("\"rssi\":%d,\"snr\":%.1f", rssi_, (double)snr_);
    else j.add("\"rssi\":null,\"snr\":null");
}

// The last the timer said, also once the link is down: age tells.
size_t Link::brief(uint32_t nowMs, char* out, size_t cap) const {
    TextOut j{out, cap};
    age(j, nowMs);
    j.wrote(hw::formatBattery(power(), j.at(), j.room()));
    j.add(",\"resting\":%s,", !haveStatus_ || !resting_.known ? "null" : resting_.value ? "true" : "false");
    toTimer(j);
    j.add(",\"from_timer\":{");
    fromTimer(j);
    j.add("}");
    return j.length();
}

// Whose answer it is: two timers can have the same number for their start.
void Link::timerId(TextOut& j) const {
    if (timerId_) j.add("\"timer_id\":\"%08lX\",", (unsigned long)timerId_);
    else j.add("%s", "\"timer_id\":null,");
}

int Link::state(const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len) const {
    if (reading(nowMs))
        return reply(503, "{\"ok\":false,\"error\":\"reading the race from the timer\",\"reading\":true}", out, cap, len);
    long since = 0;
    formInt(form, "since", &since);
    TextOut j{out, cap};
    bool up = linkUp(nowMs);
    unsigned lostRecent = 0;
    for (unsigned i = 0; i < lossSeen_; ++i) lostRecent += (lossBits_ >> i) & 1;
    j.add("{\"via\":\"gate\",");
    timerId(j);
    j.add("\"run\":%lu,\"older_coming\":%s,\"link\":{\"up\":%s,", (unsigned long)run_, olderComing() ? "true" : "false", up ? "true" : "false");
    age(j, nowMs);
    j.add("\"polls\":%lu,\"sent\":%lu,\"replies\":%lu,\"lost\":%lu,\"loss\":%u,\"send_fails\":%lu,"
          "\"foreign\":%lu,\"gaps\":%lu,\"lost_passes\":%lu,",
          (unsigned long)polls_, (unsigned long)sent_, (unsigned long)replies_, (unsigned long)lost_,
          lossSeen_ ? lostRecent * 100 / lossSeen_ : 0, (unsigned long)sendFails_, (unsigned long)foreign_,
          (unsigned long)gaps_, (unsigned long)lostPasses_);
    if (replies_) j.add("\"rssi\":%d,\"snr\":%.1f,\"rtt_ms\":%lu,\"rtt_max_ms\":%lu,", rssi_, (double)snr_,
                        (unsigned long)rttMs_, (unsigned long)rttMaxMs_);
    else j.add("\"rssi\":null,\"snr\":null,\"rtt_ms\":null,\"rtt_max_ms\":null,");
    toTimer(j);
    if (haveBad_) j.add(",\"timer_bad\":{\"crc\":%lu,\"header\":%lu}", (unsigned long)badCrc_, (unsigned long)badHeader_);
    else j.add("%s", ",\"timer_bad\":null");
    j.add(",\"from_timer\":{");
    fromTimer(j);
    j.add(",");
    // The base station's receiver: what the timer's packets compete with.
    if (haveNoise_ && nowMs - noiseAtMs_ < kNoiseStaleMs)
        j.add("\"noise\":%d,\"noise_peak\":%d},", noiseDbm_, noisePeakDbm_);
    else j.add("\"noise\":null,\"noise_peak\":null},");
    j.add("\"sf\":%u,\"bw_khz\":%lu,\"snr_floor\":%.1f,\"poll_ms\":%lu,", mod_.sf,
          (unsigned long)(mod_.bwHz / 1000), (double)air::snrLimitDb(mod_.sf), (unsigned long)cycleMs_);
    j.add("\"idle\":%s,", up && !busy(nowMs) ? "true" : "false");
    j.add("\"modem\":\"%s\"},", modem_);

    if (boot_) {
        j.add("\"timer\":{\"boot\":%u,\"race\":%u,", boot_, haveStatus_ ? raceTold_ : race_);
        if (haveStatus_)
            j.add("\"now\":%lu,\"start\":%lu,\"seats\":%u,", (unsigned long)(timerMs_ + (nowMs - timerAtMs_)),
                  (unsigned long)raceStartMs_, seatsOn_);
        else
            j.add("\"now\":null,\"start\":null,\"seats\":null,");
        // The last the timer said, also once the link is down.
        j.add("\"power\":");
        if (haveStatus_ && havePower_) j.wrote(hw::formatPower(power_, j.at(), j.room()));
        else j.add("null");
        j.add(",\"gps\":");
        if (haveStatus_ && havePower_) j.wrote(hw::formatGps(gps_, j.at(), j.room()));
        else j.add("null");
        j.add(",\"saving\":");
        if (haveStatus_ && haveSaving_) j.wrote(hw::formatSaving(saving_, j.at(), j.room()));
        else j.add("null");
        int64_t utc;
        if (haveStatus_ && wall_.utc(upMs_, &utc)) j.add(",\"utc\":%lld,\"utc_from\":%s", (long long)utc, walltime::fromJson(wall_.from()));
        else j.add(",\"utc\":null,\"utc_from\":null");
        if (haveStatus_ && receiverStopped_.known)
            j.add(",\"receiver_stopped\":%s", receiverStopped_.value ? "true" : "false");
        else j.add(",\"receiver_stopped\":null");
        if (haveStatus_ && resting_.known) j.add(",\"resting\":%s", resting_.value ? "true" : "false");
        else j.add(",\"resting\":null");
        j.add(",\"laprf\":{\"client\":%s,\"race\":%u},", lapRFClient_ ? "true" : "false", lapRFRace_);
        if (haveStatus_ && haveLevels_) {
            j.add("\"levels\":[");
            for (unsigned i = 0; i < gate::kSeats; ++i) j.add("%s%u", i ? "," : "", levels_[i]);
            j.add("]},");
        } else {
            j.add("\"levels\":null},");
        }
    } else {
        j.add("\"timer\":null,");
    }
    if (slotPages_ == kAllPages) {
        j.add("\"slots\":[");
        for (unsigned i = 0; i < gate::kSeats; ++i)
            j.add("%s{\"on\":%s,\"mhz\":%u,\"t\":%u}", i ? "," : "", slots_[i].on ? "true" : "false", slots_[i].mhz,
                  slots_[i].threshold);
        j.add("],");
    } else {
        j.add("\"slots\":null,");
    }
    if (detectRead_) {
        j.add("\"detect\":{");
        j.wrote(detectjson::settings(gate::commonSettings(detect_), j.at(), j.room()));
        j.add(",\"seats\":[");
        for (unsigned i = 0; i < gate::kSeats; ++i) {
            detect::SeatView v = gate::seatView(detect_.seats[i]);
            // Exactly the slot's t, by which the page tells that it is in force.
            if (v.atThreshold && slotPages_ == kAllPages) v.enter = slots_[i].threshold;
            if (i) j.add(",");
            j.wrote(detectjson::seat(v, j.at(), j.room()));
        }
        j.add("]},");
    } else {
        j.add("\"detect\":null,");
    }
    j.add("\"find\":");
    if (detectRead_) j.wrote(find::json(find_, j.at(), j.room()));
    else j.add("null");
    j.add(",");
    j.add("\"air\":");
    if (listens_) {
        j.add("{\"on\":%s,\"heard\":[", listening_ ? "true" : "false");
        const uint32_t since = (nowMs - heardReadMs_) / 1000;
        for (unsigned i = 0; i < heard_.count; ++i) {
            who::View::Item h = heard_.items[i];
            h.ago = (uint8_t)(h.ago + since < 255 ? h.ago + since : 255);
            if (i) j.add(",");
            j.wrote(who::json(h, j.at(), j.room()));
        }
        j.add("]}");
    } else {
        j.add("null");
    }
    j.add(",");
    if (raceFormat()) {
        j.add("\"race\":{");
        j.wrote(racejson::state(session_, raceState_, nextMs_, j.at(), j.room()));
        j.add(",\"format\":");
        j.wrote(racejson::format(format_, j.at(), j.room()));
        j.add(",\"rounds\":[");
        for (unsigned i = 0; i < heldRounds_; ++i) {
            if (i) j.add(",");
            j.wrote(racejson::round(rounds_[i], j.at(), j.room()));
        }
        j.add("]},");
    } else {
        j.add("\"race\":null,");
    }
    if (raceFormat() || (haveStatus_ && !haveRace_)) j.add("\"race_mode\":%s,", haveRace_ ? "true" : "false");
    else j.add("\"race_mode\":null,");
    j.add("\"cmd\":{\"pending\":%u,\"failed\":%lu,\"late\":%lu,\"waiting\":", cmdCount_, (unsigned long)cmdFailed_, (unsigned long)cmdLate_);
    // The page's oldest that is neither confirmed nor told as failed. Not
    // sent any more it may still have been carried out.
    const Cmd* waits = nullptr;
    for (unsigned i = 0; i < cmdCount_ && !waits; ++i)
        if (cmds_[i].page && !cmds_[i].told) waits = &cmds_[i];
    if (waits) {
        char what[40];
        nameOf(kindOf(waits->cmd, waits->args), what, sizeof what);
        const uint32_t age = nowMs - waits->queuedMs;
        j.add("{\"what\":\"%s\",\"ms\":%lu,\"sending\":%s},", what, (unsigned long)age, age <= waits->lifeMs ? "true" : "false");
    } else {
        j.add("null,");
    }
    j.add("\"error\":");
    char why[128];
    addError(why, sizeof why);
    if (why[0]) j.add("\"%s\"},", why);
    else j.add("null},");

    uint32_t first = since < 0 ? 1 : (uint32_t)since + 1;
    uint32_t oldest = nextN_ > kPasses ? nextN_ - kPasses : 1;
    if (first < oldest) first = oldest;
    j.add("\"passes\":[");
    unsigned shown = 0;
    uint32_t n = first;
    for (; n < nextN_ && shown < kPassesPerAnswer; ++n, ++shown) {
        const StoredPass& s = *pass(n);
        j.add("%s{\"n\":%lu,\"boot\":%u,\"id\":%u,\"seat\":%u,\"ms\":%lu,\"peak\":%u%s}", shown ? "," : "",
              (unsigned long)n, s.boot, s.id, s.seat, (unsigned long)s.ms, laprf::levelOf(s.peak), s.peak & laprf::kDoubt ? ",\"doubt\":1" : "");
    }
    j.add("],\"next\":%lu}", (unsigned long)(n - 1));
    if (j.full) return reply(500, "{\"ok\":false,\"error\":\"answer too long\"}", out, cap, len);
    *len = j.n;
    return 200;
}

}  // namespace base
