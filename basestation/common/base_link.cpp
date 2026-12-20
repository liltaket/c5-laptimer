#include "base_link.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace base {
namespace {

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

int error(const char* why, char* out, size_t cap, size_t* len) {
    char text[96];
    snprintf(text, sizeof text, "{\"ok\":false,\"error\":\"%s\"}", why);
    return reply(400, text, out, cap, len);
}

}  // namespace

bool formText(const char* form, const char* key, char* out, size_t cap) {
    if (!form || !cap) return false;
    size_t k = strlen(key);
    for (const char* p = form; *p;) {
        if (!strncmp(p, key, k) && p[k] == '=') {
            p += k + 1;
            size_t n = strcspn(p, "&");
            if (n >= cap) return false;
            memcpy(out, p, n);
            out[n] = 0;
            return true;
        }
        const char* amp = strchr(p, '&');
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

bool formInt(const char* form, const char* key, long* out) {
    char text[16];
    if (!formText(form, key, text, sizeof text) || !text[0]) return false;
    char* end;
    long v = strtol(text, &end, 10);
    if (*end) return false;
    *out = v;
    return true;
}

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
    maxAirUs_ = air::airtimeUs(m, sx::kMaxPayload);
    uint32_t idle = kIdleShare * (air::airtimeUs(m, gate::kPollBytes) / 1000 + 1);
    idleMs_ = idle > kPollEveryMs ? idle : kPollEveryMs;
    replyWaitMs_ = 2 * (maxAirUs_ / 1000 + 1) + kReplyTurnMs;
    // Polls may wait for the timer's budget too: as long as it takes to
    // earn back the longest reply.
    uint32_t slowest = air::kShare * (maxAirUs_ / 1000 + 1);
    if (slowest < idleMs_) slowest = idleMs_;
    linkLostMs_ = 4 * slowest > kLinkLostMs ? 4 * slowest : kLinkLostMs;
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
    haveUpSnr_ = true;
}

void Link::lostPoll(uint32_t nowMs) {
    awaiting_ = false;
    quick_ = false;
    timer_.spend(nowMs, maxAirUs_);   // a reply may have gone out, of any size
    ++lost_;
    lossBits_ = (lossBits_ << 1) | 1;
    if (lossSeen_ < 32) ++lossSeen_;
}

bool Link::slotsAsked() const {
    for (unsigned i = 0; i < cmdCount_; ++i)
        if (cmds_[i].cmd == gate::kCmdGetSlots || cmds_[i].cmd == gate::kCmdSetSlot) return true;
    return false;
}

void Link::popCommand() {
    for (unsigned i = 1; i < cmdCount_; ++i) cmds_[i - 1] = cmds_[i];
    --cmdCount_;
}

size_t Link::poll(uint32_t nowMs, uint8_t* out, size_t cap) {
    if (awaiting_) {
        if (nowMs - sentMs_ < replyWaitMs_) return 0;
        lostPoll(nowMs);
    }
    // A command the timer has not confirmed in time is given up: carried
    // out late, a race start would be worse than not at all.
    while (cmdCount_ && nowMs - cmds_[0].queuedMs > kCmdExpireMs) {
        ++cmdFailed_;
        cmdError_ = "the timer did not confirm a command";
        popCommand();
    }
    bool urgent = quick_ || cmdCount_;
    if (polls_) {
        if (urgent ? nowMs - lastReplyMs_ < kQuickGapMs : nowMs - sentMs_ < idleMs_) return 0;
        // A command goes even if the timer has to answer it out of its
        // reserve: there are few, and each is waited for.
        if (!cmdCount_ && timer_.leftUs(nowMs) < (int32_t)(maxAirUs_ * (urgent ? 1 : kIdleReserve))) return 0;
    }

    gate::Poll p;
    p.net = net_;
    p.boot = boot_;
    p.ack = lastId_;
    // Commands wait for the first reply: it tells which sequence numbers the
    // timer has already used.
    if (cmdCount_ && boot_) {
        Cmd& c = cmds_[0];
        if (!c.seq) {
            c.seq = nextSeq_;
            nextSeq_ = nextSeq_ == 255 ? 1 : nextSeq_ + 1;
        }
        p.cmdSeq = c.seq;
        p.cmd = c.cmd;
        p.argLen = c.argLen;
        memcpy(p.args, c.args, c.argLen);
    }
    size_t n = gate::encodePoll(p, seq_, out, cap);
    if (!n) return 0;
    uint32_t airUs = air::airtimeUs(mod_, n);
    if (polls_ && !own_.afford(nowMs, airUs)) return 0;
    own_.spend(nowMs, airUs);
    ++seq_;
    awaiting_ = true;
    quick_ = false;
    sentMs_ = nowMs;
    ++polls_;
    return n;
}

bool Link::storePasses(const gate::Reply& r, bool inOrder) {
    bool whole = true;
    for (unsigned i = 0; i < r.count; ++i) {
        const gate::Pass& p = r.passes[i];
        int16_t ahead = (int16_t)(p.id - lastId_);
        if (ahead <= 0) continue;   // already held
        // A reply starts at the oldest pass not confirmed, so a gap in it is
        // passes the timer dropped while we were away. A push starts after
        // the last one pushed: a gap there is a push missed. Its passes come
        // in the replies, and the ones after it wait here until they do.
        if (ahead > 1 && inOrder) {
            whole = false;
            if (ahead <= (int16_t)kEarly) early_[p.id % kEarly] = p, earlyIds_[p.id % kEarly] = p.id;
            continue;
        }
        if (ahead > 1) ++gaps_;
        store(p);
        lastId_ = p.id;
        // Passes that came ahead of this one.
        for (uint16_t next = (uint16_t)(lastId_ + 1); next && earlyIds_[next % kEarly] == next; ++next) {
            earlyIds_[next % kEarly] = 0;
            store(early_[next % kEarly]);
            lastId_ = next;
        }
    }
    return whole;
}

void Link::store(const gate::Pass& p) {
    StoredPass& s = passes_[nextN_ % kPasses];
    s.n = nextN_++;
    s.boot = boot_;
    s.pass = p;
}

const StoredPass* Link::pass(uint32_t n) const {
    if (!n || n >= nextN_ || nextN_ - n > kPasses) return nullptr;
    return &passes_[n % kPasses];
}

void Link::received(const uint8_t* data, size_t n, int rssi, float snr, uint32_t nowMs) {
    lorapkt::Packet pkt;
    gate::Reply r;
    if (!lorapkt::decode(data, n, pkt) || !gate::decodeReply(pkt, r) || r.net != net_) {
        ++foreign_;
        return;
    }
    timer_.spend(nowMs, air::airtimeUs(mod_, n));
    if (r.type == lorapkt::kTypeGatePush) {
        // Not an answer: the poll waited for, if any, still is. Passes from
        // a boot not heard yet wait for its first reply.
        ++pushes_;
        if (r.boot == boot_ && !storePasses(r, true)) quick_ = true;   // poll for the missed ones
        return;
    }
    if (awaiting_) {
        lossBits_ <<= 1;
        if (lossSeen_ < 32) ++lossSeen_;
    }
    awaiting_ = false;
    ++replies_;
    lastReplyMs_ = nowMs;
    rttMs_ = nowMs - sentMs_;
    if (rttMs_ > rttMaxMs_) rttMaxMs_ = rttMs_;
    rssi_ = rssi;
    snr_ = snr;

    if (r.boot != boot_) {
        // A timer start (or the first reply): its passes count from 1, and
        // its last command number tells where ours go on.
        boot_ = r.boot;
        lastId_ = 0;
        memset(earlyIds_, 0, sizeof earlyIds_);
        slotPages_ = 0;
        haveStatus_ = false;
        haveLevels_ = false;
        haveOffset_ = false;
        haveHeard_ = false;
        haveUpSnr_ = false;
        dirCount_ = dirNext_ = 0;
        nextSeq_ = r.cmdAck == 255 ? 1 : r.cmdAck + 1;
        for (unsigned i = 0; i < cmdCount_; ++i) cmds_[i].seq = 0;
        uint8_t page = 0;
        command(gate::kCmdGetSlots, &page, 1, nowMs);
        page = gate::kSlotsPerReply;
        command(gate::kCmdGetSlots, &page, 1, nowMs);
    }
    race_ = r.race;
    if (cmdCount_ && cmds_[0].seq && r.cmdAck == cmds_[0].seq) {
        Cmd done = cmds_[0];
        popCommand();
        cmdError_ = nullptr;
        if (done.cmd == gate::kCmdSetSlot) {   // read the seats back
            uint8_t page = (uint8_t)(done.args[0] / gate::kSlotsPerReply * gate::kSlotsPerReply);
            command(gate::kCmdGetSlots, &page, 1, nowMs);
        }
    }
    switch (r.type) {
    case lorapkt::kTypeGateStatus:
        timerMs_ = r.nowMs;
        timerAtMs_ = nowMs;
        if (!haveOffset_ || (int32_t)(nowMs - r.nowMs - offset_) < 0) {
            offset_ = nowMs - r.nowMs;
            offsetAtMs_ = nowMs;
            haveOffset_ = true;
        } else if (nowMs - offsetAtMs_ >= kOffsetCreepMs) {
            ++offset_;
            offsetAtMs_ = nowMs;
        }
        raceStartMs_ = r.raceStartMs;
        seatsOn_ = r.seatsOn;
        upRssi_ = r.pollRssi;
        countDirections(r);
        waiting_ = r.waiting;
        haveStatus_ = true;
        haveLevels_ = r.haveLevels;
        memcpy(levels_, r.levels, sizeof levels_);
        quick_ = waiting_ > 0;
        // The seats changed at the timer, or a read of them was given up
        // (the timer answers one only once its scan runs the seats): read
        // them again, once.
        if (!slotsAsked()) {
            bool changed = r.seatsSum && slotPages_ == kAllPages && r.seatsSum != gate::seatsSum(slots_);
            for (uint8_t page = 0; page < gate::kSeats; page += gate::kSlotsPerReply)
                if (changed || !(slotPages_ & (1u << (page / gate::kSlotsPerReply))))
                    command(gate::kCmdGetSlots, &page, 1, nowMs);
        }
        break;
    case lorapkt::kTypeGatePasses:
        storePasses(r, false);
        quick_ = true;   // maybe more
        break;
    case lorapkt::kTypeGateIdle:
        waiting_ = 0;   // the timer sends passes before this
        break;
    case lorapkt::kTypeGateSlots:
        for (unsigned i = 0; i < gate::kSlotsPerReply; ++i) slots_[r.first + i] = r.slots[i];
        slotPages_ |= (uint8_t)(1u << (r.first / gate::kSlotsPerReply));
        break;
    }
    if (cmdCount_) quick_ = true;
}

bool Link::toLocalMs(uint32_t timerMs, uint32_t* localMs) const {
    if (!haveOffset_) return false;
    *localMs = timerMs + offset_;
    return true;
}

bool Link::command(uint8_t c, const uint8_t* args, uint8_t n, uint32_t nowMs) {
    if (cmdCount_ == kCmds || n > gate::kMaxArgs) return false;
    Cmd& q = cmds_[cmdCount_++];
    q.cmd = c;
    q.seq = 0;
    q.argLen = n;
    if (n) memcpy(q.args, args, n);
    q.queuedMs = nowMs;
    quick_ = true;
    return true;
}

int Link::api(const char* method, const char* path, const char* form, uint32_t nowMs, char* out, size_t cap,
              size_t* len) {
    *len = 0;
    if (!strcmp(path, "/api/state") && !strcmp(method, "GET")) return state(form, nowMs, out, cap, len);
    if (!strcmp(path, "/api/cmd") && !strcmp(method, "POST")) return cmd(form, nowMs, out, cap, len);
    return reply(404, "{\"ok\":false,\"error\":\"no such API\"}", out, cap, len);
}

int Link::cmd(const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len) {
    char name[8];
    if (!formText(form, "cmd", name, sizeof name)) return error("need cmd", out, cap, len);
    bool ok;
    if (!strcmp(name, "start")) {
        long delay = 0;
        if (formInt(form, "delay", &delay) && (delay < 0 || delay > 60000))
            return error("delay must be 0-60000 ms", out, cap, len);
        uint8_t a[2] = {(uint8_t)delay, (uint8_t)(delay >> 8)};
        ok = command(gate::kCmdRaceStart, a, 2, nowMs);
    } else if (!strcmp(name, "stop")) {
        ok = command(gate::kCmdRaceStop, nullptr, 0, nowMs);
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
        ok = command(gate::kCmdSetSlot, a, sizeof a, nowMs);
    } else {
        return error("unknown cmd", out, cap, len);
    }
    if (!ok) return error("too many commands waiting", out, cap, len);
    return reply(200, "{\"ok\":true}", out, cap, len);
}

int Link::state(const char* form, uint32_t nowMs, char* out, size_t cap, size_t* len) const {
    long since = 0;
    formInt(form, "since", &since);
    Json j{out, cap};
    bool up = linkUp(nowMs);
    unsigned lostRecent = 0;
    for (unsigned i = 0; i < lossSeen_; ++i) lostRecent += (lossBits_ >> i) & 1;
    j.add("{\"via\":\"gate\",\"run\":%lu,\"link\":{\"up\":%s,", (unsigned long)run_, up ? "true" : "false");
    if (replies_) j.add("\"age\":%lu,", (unsigned long)(nowMs - lastReplyMs_));
    else j.add("\"age\":null,");
    j.add("\"polls\":%lu,\"sent\":%lu,\"replies\":%lu,\"lost\":%lu,\"loss\":%u,\"send_fails\":%lu,"
          "\"foreign\":%lu,\"gaps\":%lu,\"pushes\":%lu,",
          (unsigned long)polls_, (unsigned long)sent_, (unsigned long)replies_, (unsigned long)lost_,
          lossSeen_ ? lostRecent * 100 / lossSeen_ : 0, (unsigned long)sendFails_, (unsigned long)foreign_,
          (unsigned long)gaps_, (unsigned long)pushes_);
    if (replies_) j.add("\"rssi\":%d,\"snr\":%.1f,\"rtt_ms\":%lu,\"rtt_max_ms\":%lu,", rssi_, (double)snr_,
                        (unsigned long)rttMs_, (unsigned long)rttMaxMs_);
    else j.add("\"rssi\":null,\"snr\":null,\"rtt_ms\":null,\"rtt_max_ms\":null,");
    // Each way: polls the timer missed, replies that never came back.
    uint32_t sent = 0, heard = 0, back = 0;
    for (unsigned i = 0; i < dirCount_; ++i) sent += dir_[i].sent, heard += dir_[i].heard, back += dir_[i].replies;
    j.add("\"to_timer\":{");
    if (sent) j.add("\"loss\":%lu,", (unsigned long)((sent - heard) * 100 / sent));
    else j.add("\"loss\":null,");
    if (haveStatus_) j.add("\"rssi\":%d,", upRssi_);
    else j.add("\"rssi\":null,");
    if (haveUpSnr_) j.add("\"snr\":%.1f},", (double)upSnr_);
    else j.add("\"snr\":null},");
    j.add("\"from_timer\":{");
    if (heard) j.add("\"loss\":%lu,", (unsigned long)((heard - back) * 100 / heard));
    else j.add("\"loss\":null,");
    if (replies_) j.add("\"rssi\":%d,\"snr\":%.1f,", rssi_, (double)snr_);
    else j.add("\"rssi\":null,\"snr\":null,");
    // The base station's receiver: what the timer's packets compete with.
    if (haveNoise_ && nowMs - noiseAtMs_ < kNoiseStaleMs)
        j.add("\"noise\":%d,\"noise_peak\":%d},", noiseDbm_, noisePeakDbm_);
    else j.add("\"noise\":null,\"noise_peak\":null},");
    j.add("\"sf\":%u,\"bw_khz\":%lu,\"snr_floor\":%.1f,\"poll_ms\":%lu,", mod_.sf,
          (unsigned long)(mod_.bwHz / 1000), (double)air::snrLimitDb(mod_.sf), (unsigned long)idleMs_);
    j.add("\"modem\":\"%s\"},", modem_);

    if (boot_) {
        j.add("\"timer\":{\"boot\":%u,\"race\":%u,", boot_, race_);
        if (haveStatus_)
            j.add("\"now\":%lu,\"start\":%lu,\"seats\":%u,", (unsigned long)(timerMs_ + (nowMs - timerAtMs_)),
                  (unsigned long)raceStartMs_, seatsOn_);
        else
            j.add("\"now\":null,\"start\":null,\"seats\":null,");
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
    j.add("\"cmd\":{\"pending\":%u,\"failed\":%lu,\"error\":", cmdCount_, (unsigned long)cmdFailed_);
    if (cmdError_) j.add("\"%s\"},", cmdError_);
    else j.add("null},");

    uint32_t first = since < 0 ? 1 : (uint32_t)since + 1;
    uint32_t oldest = nextN_ > kPasses ? nextN_ - kPasses : 1;
    if (first < oldest) first = oldest;
    j.add("\"passes\":[");
    unsigned shown = 0;
    uint32_t n = first;
    for (; n < nextN_ && shown < kPassesPerAnswer; ++n, ++shown) {
        const StoredPass& s = passes_[n % kPasses];
        j.add("%s{\"n\":%lu,\"boot\":%u,\"id\":%u,\"seat\":%u,\"ms\":%lu,\"peak\":%u}", shown ? "," : "",
              (unsigned long)s.n, s.boot, s.pass.id, s.pass.seat, (unsigned long)s.pass.ms, s.pass.peak);
    }
    j.add("],\"next\":%lu}", (unsigned long)(n - 1));
    if (j.full) return reply(500, "{\"ok\":false,\"error\":\"answer too long\"}", out, cap, len);
    *len = j.n;
    return 200;
}

}  // namespace base
