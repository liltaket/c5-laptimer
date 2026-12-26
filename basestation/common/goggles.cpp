#include "goggles.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../firmware/src/form.h"
#include "../../firmware/src/text_out.h"

namespace goggles {
namespace {

bool idChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
}
bool validId(const char* id) {
    size_t n = strlen(id);
    if (!n || n > kIdLen) return false;
    for (const char* p = id; *p; ++p) if (!idChar(*p)) return false;
    return true;
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool usable(Uid* u) {
    u->b[0] &= 0xFE;
    return !(*u == Uid{});
}

uint8_t crc8(uint8_t crc, uint8_t byte) {   // DVB-S2, as MSP v2 has it
    crc ^= byte;
    for (int i = 0; i < 8; ++i) crc = (uint8_t)(crc & 0x80 ? (crc << 1) ^ 0xD5 : crc << 1);
    return crc;
}

// One MSP v2 command, appended.
bool command(uint16_t function, const uint8_t* payload, size_t n, uint8_t* out, size_t cap, size_t* at) {
    if (n > kMaxPayload || *at + 9 + n > cap) return false;
    uint8_t* p = out + *at;
    const uint8_t head[8] = {'$', 'X', '<', 0, (uint8_t)function, (uint8_t)(function >> 8), (uint8_t)n, 0};
    memcpy(p, head, sizeof head);
    memcpy(p + sizeof head, payload, n);
    uint8_t crc = 0;
    for (size_t i = 3; i < sizeof head + n; ++i) crc = crc8(crc, p[i]);
    p[sizeof head + n] = crc;
    *at += sizeof head + n + 1;
    return true;
}

bool within(uint32_t ms, uint32_t from) { return (int32_t)(ms - from) >= 0; }

}  // namespace

bool parseUid(const char* text, Uid* out) {
    Uid u;
    for (unsigned i = 0; i < 6; ++i) {
        unsigned v = 0, digits = 0;
        for (; *text >= '0' && *text <= '9' && digits < 4; ++text, ++digits) v = v * 10 + (unsigned)(*text - '0');
        if (!digits || digits > 3 || v > 255 || *text != (i < 5 ? ',' : 0)) return false;
        if (i < 5) ++text;
        u.b[i] = (uint8_t)v;
    }
    if (!usable(&u)) return false;
    *out = u;
    return true;
}

bool phraseUid(const char* hex, Md5 md5, Uid* out) {
    static constexpr char kBefore[] = "-DMY_BINDING_PHRASE=\"";
    uint8_t text[sizeof kBefore - 1 + kMaxPhrase + 1];
    size_t digits = strlen(hex), n = sizeof kBefore - 1;
    if (!digits || digits % 2 || digits / 2 > kMaxPhrase) return false;
    memcpy(text, kBefore, n);
    for (; *hex; hex += 2) {
        int hi = hexDigit(hex[0]), lo = hexDigit(hex[1]);
        if (hi < 0 || lo < 0) return false;
        text[n++] = (uint8_t)(hi << 4 | lo);
    }
    text[n++] = '"';
    uint8_t sum[16];
    md5(text, n, sum);
    memset(text, 0, sizeof text);
    Uid u;
    memcpy(u.b, sum, sizeof u.b);
    if (!usable(&u)) return false;
    *out = u;
    return true;
}

size_t frame(unsigned row, const char* text, uint8_t* out, size_t cap) {
    size_t n = strlen(text), at = 0;
    if (row >= kRows || n > kTextLen) return 0;
    const uint8_t clear = 2, draw = 4;
    if (!command(kSetOsd, &clear, 1, out, cap, &at)) return 0;
    if (n) {
        uint8_t write[4 + kTextLen] = {3, (uint8_t)row, (uint8_t)((kCols - n) / 2), 0};
        memcpy(write + 4, text, n);
        if (!command(kSetOsd, write, 4 + n, out, cap, &at)) return 0;
    }
    return command(kSetOsd, &draw, 1, out, cap, &at) ? at : 0;
}

size_t clockFrame(int64_t localMs, uint8_t* out, size_t cap) {
    int64_t s = (localMs + 500) / 1000, days = s / 86400;
    unsigned second = (unsigned)(s % 86400), year = 1970, month = 0;
    auto leap = [](unsigned y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); };
    for (; days >= 365 + leap(year); ++year) days -= 365 + leap(year);
    static const uint8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    auto length = [&] { return kDays[month] + (month == 1 && leap(year)); };
    for (; days >= length(); ++month) days -= length();
    const uint8_t p[6] = {(uint8_t)(year - 1900),       (uint8_t)month,              (uint8_t)(days + 1),
                          (uint8_t)(second / 3600), (uint8_t)(second / 60 % 60), (uint8_t)(second % 60)};
    size_t n = 0;
    return command(kSetClock, p, sizeof p, out, cap, &n) ? n : 0;
}

uint32_t hundredths(uint32_t ms) {
    uint32_t down = ms / 10, over = ms % 10;
    if (over != 5) return down + (over > 5);
    // Halfway: the page rounds the nearest number a double has, up if that is
    // not below the half. fma() tells which side it is on.
    double s = ms / 1000.0;
    return down + (fma(s, 1000.0, -(double)ms) >= 0);
}

void lapText(uint32_t lapMs, uint32_t bestMs, char* out) {
    auto put = [&out](uint32_t h) {
        out += snprintf(out, 12, "%u.%02u", (unsigned)(h / 100) % 100000000u, (unsigned)(h % 100));
    };
    uint32_t lap = hundredths(lapMs), best = hundredths(bestMs);
    put(lap);
    if (!bestMs) return;
    *out++ = ' ';
    *out++ = lap < best ? '-' : '+';
    put(lap < best ? best - lap : lap - best);
}

int Settings::find(const char* id) const {
    for (unsigned i = 0; i < kPilots; ++i)
        if (pilots[i].id[0] && !strcmp(pilots[i].id, id)) return (int)i;
    return -1;
}

bool Settings::valid() const {
    if (version != kVersion || row >= kRows || !minLapMs || minLapMs > maxLapMs) return false;
    for (const Pilot& p : pilots)
        if (p.id[kIdLen] || (p.id[0] && !validId(p.id))) return false;
    for (const Seat& s : seats)
        if (s.pilot < -1 || s.pilot >= (int)kPilots || (s.pilot >= 0 && !pilots[s.pilot].id[0])) return false;
    return true;
}

bool Goggles::restore(const void* data, size_t n) {
    Settings s;
    if (n != sizeof s) return false;
    memcpy(&s, data, n);
    if (!s.valid()) return false;
    s_ = s;
    return true;
}

// From when a seat's passes are its pilot's, once the timer's clock is known.
void Goggles::place(Settings::Seat& seat, const base::Link& link) const {
    uint32_t offset;
    if (seat.placed || !link.toLocalMs(0, &offset)) return;
    seat.placed = true;
    seat.boot = link.boot();
    seat.sinceMs = assignedMs_[&seat - s_.seats] - offset;
}

const char* Goggles::change(const char* form, const base::Link& link, uint32_t nowMs, Md5 md5, bool* save) {
    Settings to = s_;
    bool changed = false, moved[gate::kSeats] = {};
    char text[2 * kMaxPhrase + 1];
    long v, w;
    int tested = -1, renewed = -1, corrected = -1;
    uint32_t bestMs = 0;
    bool known = false;
    if (form::text(form, "pilot", text, sizeof text)) {
        char id[kIdLen + 1];
        if (!validId(text)) return "not a pilot id";
        strcpy(id, text);
        int at = to.find(id);
        Uid uid;
        bool byUid = form::text(form, "uid", text, sizeof text);
        if (byUid && !parseUid(text, &uid)) return "a UID is six numbers from 0 to 255 with commas between";
        bool byPhrase = !byUid && form::text(form, "phrase", text, sizeof text);
        if (byPhrase) {
            bool ok = phraseUid(text, md5, &uid);
            memset(text, 0, sizeof text);
            if (!ok) return "a binding phrase is 1 to 64 bytes, in hex";
        }
        if (byUid || byPhrase) {
            for (unsigned i = 0; at < 0 && i < kPilots; ++i) if (!to.pilots[i].id[0]) at = (int)i;
            if (at < 0) return "no room for more pilots with goggles";
            strcpy(to.pilots[at].id, id);
            to.pilots[at].uid = uid;
            renewed = at;
            changed = true;
        } else if (form::integer(form, "forget", &v) && v == 1) {
            if (at >= 0) {
                to.pilots[at] = Settings::Pilot{};
                for (unsigned i = 0; i < gate::kSeats; ++i)
                    if (to.seats[i].pilot == at) to.seats[i] = Settings::Seat{}, moved[i] = true;
                renewed = at;
                changed = true;
            }
        } else if (form::text(form, "to", text, sizeof text)) {
            if (!validId(text)) return "not a pilot id";
            if (at < 0) return "this pilot has no goggles set";
            if (to.find(text) >= 0) return "the other pilot has goggles already";
            strcpy(to.pilots[at].id, text);
            for (unsigned i = 0; i < gate::kSeats; ++i)
                if (to.seats[i].pilot == at) to.seats[i] = Settings::Seat{}, moved[i] = true;
            renewed = at;
            changed = true;
        } else if (form::integer(form, "test", &v) && v == 1) {
            if (at < 0) return "this pilot has no goggles set";
            tested = at;
        } else if (form::integer(form, "best", &v)) {
            if (at < 0) return "this pilot has no goggles set";
            if (v < 0 || v > kMaxLapMs) return "best must be 0 to 3600000 ms";
            corrected = at;
            bestMs = (uint32_t)v;
        } else {
            return "give uid, phrase, forget, to, test or best with a pilot";
        }
        known = true;
    }
    char list[gate::kSeats * (kIdLen + 1)];
    if (form::text(form, "seats", list, sizeof list)) {
        const char* p = list;
        for (unsigned i = 0; i < gate::kSeats; ++i) {
            size_t n = strcspn(p, ",");
            char id[kIdLen + 1];
            if (n > kIdLen || p[n] != (i + 1 < gate::kSeats ? ',' : 0)) return "seats is eight pilot ids with commas between";
            memcpy(id, p, n);
            id[n] = 0;
            p += n + 1;
            if (!strcmp(id, "*")) continue;
            if (n && !validId(id)) return "not a pilot id";
            int8_t pilot = (int8_t)(n ? to.find(id) : -1);
            if (to.seats[i].pilot == pilot) continue;
            to.seats[i] = Settings::Seat{};
            to.seats[i].pilot = pilot;
            moved[i] = changed = true;
        }
        known = true;
    }
    if (form::integer(form, "row", &v)) {
        if (v < 0 || v >= (long)kRows) return "row must be 0 to 17";
        changed |= to.row != v;
        to.row = (uint8_t)v;
        known = true;
    }
    if (form::integer(form, "min_lap", &v) && form::integer(form, "max_lap", &w)) {
        if (v < 1 || v > w || w > kMaxLapMs) return "min_lap must be 1 ms or more, and max_lap not below it";
        changed |= to.minLapMs != (uint32_t)v || to.maxLapMs != (uint32_t)w;
        to.minLapMs = (uint32_t)v;
        to.maxLapMs = (uint32_t)w;
        known = true;
    }
    bool fresh[kPilots] = {};
    char ids[kPilots * (kIdLen + 1)];
    if (form::text(form, "fresh", ids, sizeof ids)) {
        bool all = !strcmp(ids, "1");
        for (bool& f : fresh) f = all;
        for (char *p = ids, *comma; !all; p = comma + 1) {
            comma = strchr(p, ',');
            if (comma) *comma = 0;
            if (!validId(p)) return "fresh is 1 or pilot ids with commas between";
            int at = to.find(p);
            if (at >= 0) fresh[at] = true;
            if (!comma) break;
        }
        known = true;
    }
    if (!known) return "nothing to change";

    s_ = to;
    if (renewed >= 0) best_[renewed] = 0, screens_[renewed] = Screen{};
    if (renewed >= 0 && renewed == last_) last_ = -1;
    if (corrected >= 0) best_[corrected] = bestMs;
    for (unsigned i = 0; i < kPilots; ++i) if (fresh[i]) best_[i] = 0;
    for (unsigned i = 0; i < gate::kSeats; ++i) {
        if (moved[i]) {
            assignedMs_[i] = nowMs;
            runs_[i] = Run{};
            rounds_[i] = InRound{};
        } else if (int at = s_.seats[i].pilot; at >= 0 && fresh[at]) {
            uint32_t offset;
            runs_[i] = Run{};
            runs_[i].haveFrom = link.toLocalMs(0, &offset);
            if (runs_[i].haveFrom) runs_[i].fromMs = nowMs - offset;
        }
        place(s_.seats[i], link);
    }
    if (tested >= 0) show(tested, "LAP TIMES HERE");
    *save = changed;
    return nullptr;
}

int Goggles::api(const char* method, const char* form, const base::Link& link, uint32_t nowMs, Md5 md5, const Radio& radio,
                 bool* save, char* out, size_t cap, size_t* len) {
    *save = false;
    TextOut j{out, cap};
    int status = 200;
    if (!strcmp(method, "POST")) {
        const char* why = change(form, link, nowMs, md5, save);
        if (why) j.add("{\"ok\":false,\"error\":\"%s\"}", why), status = 400;
        else j.add("{\"ok\":true}");
    } else {
        j.add("{\"row\":%u,\"min_lap\":%lu,\"max_lap\":%lu,\"pilots\":[", s_.row, (unsigned long)s_.minLapMs, (unsigned long)s_.maxLapMs);
        const char* sep = "";
        for (const Settings::Pilot& p : s_.pilots) if (p.id[0]) j.add("%s\"%s\"", sep, p.id), sep = ",";
        j.add("],\"seats\":[");
        for (unsigned i = 0; i < gate::kSeats; ++i) {
            if (i) j.add(",");
            if (s_.seats[i].pilot < 0) j.add("null");
            else j.add("\"%s\"", s_.pilots[s_.seats[i].pilot].id);
        }
        j.add("],\"silent\":[");
        sep = "";
        for (unsigned i = 0; i < kPilots; ++i)
            if (s_.pilots[i].id[0] && screens_[i].missed >= kSilentTexts) j.add("%s\"%s\"", sep, s_.pilots[i].id), sep = ",";
        j.add("],\"radio\":{\"on\":%s,\"sent\":%lu,\"answered\":%lu,\"error\":", radio.on ? "true" : "false", (unsigned long)radio.sent,
            (unsigned long)radio.answered);
        if (radio.error) j.add("\"%s\"}}", radio.error);
        else j.add("null}}");
    }
    *len = j.length();
    return j.full ? 500 : status;
}

void Goggles::follow(const base::Link& link, uint32_t nowMs) {
    haveLocal_ = link.localTime(&localMs_);
    localAtMs_ = nowMs;
    if (!link.boot() || !link.haveStatus()) return;
    if (net_ != link.net()) {   // another timer: since when a seat is its pilot's is on that one's clock
        if (net_)
            for (Settings::Seat& s : s_.seats) s.placed = false;
        net_ = link.net();
    }
    if (run_ != link.passRun() || boot_ != link.boot()) {
        // The passes come again from the start, or the timer has started again.
        if (run_ != link.passRun()) next_ = 1;
        run_ = link.passRun();
        boot_ = link.boot();
        for (Run& r : runs_) r = Run{};
        for (InRound& r : rounds_) r = InRound{};
        memset(best_, 0, sizeof best_);
    }
    // A pass waits until its round is known, and the passes before it: the
    // first one held would else end a lap from the round's start.
    if (link.raceStale() || link.olderComing()) return;
    for (Settings::Seat& s : s_.seats) if (s.pilot >= 0) place(s, link);
    for (; next_ <= link.passCount(); ++next_) {
        const base::StoredPass* p = link.pass(next_);
        if (p && p->boot == boot_ && p->seat < gate::kSeats) pass(link, p->pass(), nowMs);
    }
}

void Goggles::pass(const base::Link& link, const gate::Pass& p, uint32_t nowMs) {
    const Settings::Seat& seat = s_.seats[p.seat];
    if (seat.pilot < 0 || !seat.placed || (seat.boot == boot_ && !within(p.ms, seat.sinceMs))) return;
    const racelogic::Round* round = nullptr;
    for (unsigned i = 0; i < link.roundCount(); ++i) {
        const racelogic::Round& r = link.round(i);
        if (within(p.ms, r.startMs) && (!r.endMs || within(r.endMs, p.ms))) round = &r;
    }
    uint32_t lap = 0, best = 0;
    // Outside rounds, by the page's limits. A round's passes count here too.
    Run& run = runs_[p.seat];
    uint32_t gap = p.ms - run.lastMs;
    bool before = run.haveFrom && !within(p.ms, run.fromMs);   // the new session: a pass that came late
    if (!before && (!run.on || gap >= s_.minLapMs)) {
        if (run.on && gap <= s_.maxLapMs) {
            uint32_t& b = best_[seat.pilot];
            lap = gap;
            best = b;
            if (!b || gap < b) b = gap;
        }
        run.on = true;
        run.lastMs = p.ms;
    }
    if (round) {
        lap = best = 0;
        InRound& r = rounds_[p.seat];
        if (!r.any || r.startMs != round->startMs) {
            r = InRound{};
            r.any = true;
            r.startMs = round->startMs;
        }
        bool clockOnly = !r.in && round->holeshot;
        uint32_t t = p.ms - (r.in ? r.lastMs : r.startMs);
        if (r.done || (!clockOnly && t < round->minLapDs * 100u)) return;
        r.in = true;
        r.lastMs = p.ms;
        if (!clockOnly) {
            ++r.laps;
            lap = t;
            best = r.bestMs;
            if (!r.bestMs || t < r.bestMs) r.bestMs = t;
        }
        r.done = round->endBy == racelogic::EndBy::Laps ? r.laps >= round->laps
                                                        : within(p.ms, round->startMs + round->mins * 60000u);
    }
    uint32_t local;
    if (!lap || !link.toLocalMs(p.ms, &local) || (int32_t)(nowMs - local) > (int32_t)kLateMs) return;
    char text[kTextLen + 1];
    lapText(lap, best, text);
    show(seat.pilot, text);
}

void Goggles::show(int pilot, const char* text) {
    Screen& s = screens_[pilot];
    strcpy(s.text, text);
    s.sends = kSends;
    s.shown = s.heard = false;
}

void Goggles::told(bool answered) {
    if (last_ < 0) return;
    Screen& s = screens_[last_];
    if (answered) s.heard = true, s.missed = 0;
    else if (lastOfText_ && !s.heard && s.missed < kSilentTexts) ++s.missed;
    last_ = -1;
}

bool Goggles::next(uint32_t nowMs, uint32_t round, Uid* to, uint8_t* out, size_t* n) {
    for (unsigned i = 0; i < kPilots; ++i) {
        Screen& s = screens_[i];
        if (!s_.pilots[i].id[0]) continue;
        if (s.shown && nowMs - s.shownMs >= kShowMs) {
            s.shown = false;
            s.text[0] = 0;
            s.sends = kSends;
        }
        if (s.haveRound && s.round == round) continue;
        if (!s.sends && haveLocal_ && (!s.haveClock || nowMs - s.clockMs >= kClockEveryMs)) {
            *n = clockFrame(localMs_ + (nowMs - localAtMs_), out, kMaxFrame);
            *to = s_.pilots[i].uid;
            s.clockMs = nowMs;
            s.haveClock = s.haveRound = true;
            s.round = round;
            last_ = (int)i, lastOfText_ = false;
            return *n > 0;
        }
        if (!s.sends) continue;
        *n = frame(s_.row, s.text, out, kMaxFrame);
        *to = s_.pilots[i].uid;
        if (s.text[0] && !s.shown) s.shown = true, s.shownMs = nowMs;
        --s.sends;
        last_ = (int)i, lastOfText_ = s.text[0] && !s.sends;
        s.round = round;
        s.haveRound = true;
        return *n > 0;
    }
    return false;
}

}  // namespace goggles
