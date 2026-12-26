#include "goggles.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../../firmware/src/form.h"
#include "../../firmware/src/laprf_usb.h"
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

// Whose a kept choice is: FNV-1a of the id.
uint32_t mark(const char* id) {
    uint32_t h = 2166136261u;
    for (; *id; ++id) h = (h ^ (uint8_t)*id) * 16777619u;
    return h;
}

// What the page sends anew after its next answer: 409.
constexpr char kNewerPass[] = "a newer pass has come", kOtherStart[] = "another start of the timer", kNoRound[] = "no such round";

bool over(const racelogic::Round& round, uint16_t laps, uint32_t lastMs) {   // for a pilot in it
    return round.endBy == racelogic::EndBy::Laps ? laps >= round.laps : within(lastMs, round.startMs + round.mins * 60000u);
}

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

bool validShow(long show) {
    int chosen = 0;
    for (long bits = show; bits > 0; bits >>= 1) chosen += bits & 1;
    return show >= 0 && show < 2 * kRow && chosen <= 3;
}

void Tally::lap(uint32_t ms, bool sure) {
    if (n < UINT16_MAX) ++n;
    if (!sure) return cut();
    if (!best || ms < best) best = ms;
    if (a && (!row || a + b + ms < row)) row = a + b + ms;
    a = b;
    b = ms;
}

void lineText(uint8_t show, const Line& l, char* out) {
    TextOut j{out, kTextLen + 1};
    *out = 0;
    auto put = [&](uint8_t what, const char* before, uint32_t h) {
        if (!(show & what)) return;
        j.add("%s%s", !j.n ? "" : show == kShowAtFirst ? " " : "  ", before);
        if (what == kNumber) j.add("%lu", (unsigned long)h);
        else j.add("%lu.%02lu", (unsigned long)(h / 100), (unsigned long)(h % 100));
    };
    const uint32_t lap = hundredths(l.lap), best = hundredths(l.before);
    put(kNumber, "LAP ", l.n);
    put(kLast, "", lap);
    if (l.before) put(kGap, lap < best ? "-" : "+", lap < best ? best - lap : lap - best);
    if (l.best) put(kBest, "BEST ", hundredths(l.best));
    if (l.row) put(kRow, "3 IN ROW ", hundredths(l.row));
    if (j.full) *out = 0;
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

void Goggles::restoreShows(const void* data, size_t n) {
    Shows kept;
    if (n != sizeof kept) return;
    memcpy(&kept, data, n);
    if (kept.version != Shows::kVersion) return;
    for (unsigned i = 0; i < kPilots; ++i)
        if (s_.pilots[i].id[0] && kept.whose[i] == mark(s_.pilots[i].id) && validShow(kept.show[i])) shows_[i] = kept.show[i];
}

Shows Goggles::shows() const {
    Shows out;
    for (unsigned i = 0; i < kPilots; ++i)
        if (s_.pilots[i].id[0]) out.show[i] = shows_[i], out.whose[i] = mark(s_.pilots[i].id);
    return out;
}

// From when a seat's passes are its pilot's, once the timer's clock is known.
void Goggles::place(Settings::Seat& seat, const base::Link& link) const {
    uint32_t offset;
    if (seat.placed || !link.toLocalMs(0, &offset)) return;
    seat.placed = true;
    seat.boot = link.boot();
    seat.sinceMs = assignedMs_[&seat - s_.seats] - offset;
}

const char* Goggles::soFar(int pilot, const char* text, const char* form, const base::Link& link) {
    static constexpr char kWrong[] = "so_far is nine whole numbers: boot, upto, n, best, row3, a, b, last, doubt";
    uint32_t v[9];
    for (unsigned i = 0; i < 9; ++i) {
        uint64_t x = 0;
        unsigned digits = 0;
        for (; *text >= '0' && *text <= '9' && digits < 11; ++text, ++digits) x = x * 10 + (unsigned)(*text - '0');
        if (!digits || x > UINT32_MAX || *text != (i < 8 ? ',' : 0)) return kWrong;
        ++text;
        v[i] = (uint32_t)x;
    }
    constexpr uint32_t kMost = kMaxLapMs;
    if (v[2] > UINT16_MAX || v[3] > kMost || v[4] > 3 * kMost || v[5] > kMost || v[6] > kMost || (v[5] && !v[6]) || v[8] > 1) return kWrong;
    if (!boot_ || v[0] != boot_ || boot_ != link.boot() || run_ != link.passRun()) return kOtherStart;
    // Also one that waits for its round to be known: it would count twice.
    if (next_ <= link.passCount() || (past_[pilot].any && !within(v[1], past_[pilot].newestMs))) return kNewerPass;
    Tally laps;
    laps.n = (uint16_t)v[2];
    laps.best = v[3], laps.row = v[4], laps.a = v[5], laps.b = v[6];
    const uint32_t last = v[7];
    unsigned seat = 0;
    while (seat < gate::kSeats && s_.seats[seat].pilot != pilot) ++seat;
    if (!form::has(form, "round")) {
        past_[pilot].laps = laps;
        if (seat < gate::kSeats) runs_[seat].on = last, runs_[seat].lastMs = last, runs_[seat].doubt = v[8];
        return nullptr;
    }
    char start[12];
    const racelogic::Round* round = nullptr;
    if (seat < gate::kSeats && form::text(form, "round", start, sizeof start))
        for (unsigned i = 0; i < link.roundCount(); ++i)
            if (link.round(i).startMs == strtoul(start, nullptr, 10) && !link.round(i).endMs) round = &link.round(i);
    if (!round) return kNoRound;
    InRound& r = rounds_[seat];
    r = InRound{};
    r.any = true;
    r.startMs = round->startMs;
    r.in = last;
    r.lastMs = last;
    r.doubt = v[8];
    r.laps = laps;
    r.done = r.in && over(*round, laps.n, last);
    return nullptr;
}

const char* Goggles::change(const char* form, const base::Link& link, uint32_t nowMs, Md5 md5, bool* save) {
    Settings to = s_;
    bool changed = false, moved[gate::kSeats] = {};
    char text[2 * kMaxPhrase + 1];
    long v, w;
    int tested = -1, renewed = -1, chosen = -1, corrected = -1;
    uint8_t choice = kShowAtFirst;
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
            if (!to.pilots[at].id[0]) chosen = at;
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
            if (!shows_[at]) return "nothing is chosen for these goggles";
            tested = at;
        } else if (form::has(form, "show")) {
            if (at < 0) return "this pilot has no goggles set";
            if (!form::integer(form, "show", &v) || !validShow(v)) return "show is at most three of 1, 2, 4, 8 and 16";
            if (shows_[at] != v) chosen = at, choice = (uint8_t)v, changed = true;
        } else if (form::has(form, "so_far")) {
            if (at < 0) return "this pilot has no goggles set";
            if (!form::text(form, "so_far", text, sizeof text)) text[0] = 0;
            corrected = at;   // alone in its request, as it can be refused
        } else {
            return "give uid, phrase, forget, to, show, test or so_far with a pilot";
        }
        known = true;
    }
    if (corrected >= 0) return soFar(corrected, text, form, link);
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
    if (renewed >= 0) past_[renewed] = Past{}, screens_[renewed] = Screen{};
    if (renewed >= 0 && renewed == last_) last_ = -1;
    if (chosen >= 0) shows_[chosen] = choice, screens_[chosen].haveSent = false;
    for (unsigned i = 0; i < kPilots; ++i) if (fresh[i]) past_[i].laps = Tally{};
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
    if (tested >= 0) show(tested, kExample, true);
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
        if (why) j.add("{\"ok\":false,\"error\":\"%s\"}", why), status = why == kNewerPass || why == kOtherStart || why == kNoRound ? 409 : 400;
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
        j.add("],\"show\":[");
        sep = "";
        for (unsigned i = 0; i < kPilots; ++i) if (s_.pilots[i].id[0]) j.add("%s%u", sep, shows_[i]), sep = ",";
        j.add("],\"lines\":[");
        sep = "";
        for (unsigned i = 0; i < kPilots; ++i) {
            if (!s_.pilots[i].id[0]) continue;
            const Screen& screen = screens_[i];
            char line[kTextLen + 1];
            lineText(shows_[i], screen.haveSent ? screen.sent : kExample, line);
            j.add("%s[\"%s\",", sep, line);
            if (screen.haveSent) j.add("%lu]", (unsigned long)((nowMs - screen.sentMs) / 1000));
            else j.add("null]");
            sep = ",";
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
        for (Past& p : past_) p = Past{};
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
    Past& past = past_[seat.pilot];
    if (!past.any || within(p.ms, past.newestMs)) past.any = true, past.newestMs = p.ms;
    const bool doubt = p.peak & laprf::kDoubt;
    Line line;   // of the lap this pass ends: lap is 0 if it ends none
    auto count = [&line](Tally& laps, uint32_t ms, bool sure) {
        const uint32_t before = sure ? laps.best : 0;
        laps.lap(ms, sure);
        line = {laps.n, ms, before, laps.best, laps.row};
    };
    // Outside rounds, by the page's limits. A round's passes count here too.
    Run& run = runs_[p.seat];
    uint32_t gap = p.ms - run.lastMs;
    bool before = run.haveFrom && !within(p.ms, run.fromMs);   // the new session: a pass that came late
    if (!before && (!run.on || gap >= s_.minLapMs)) {
        if (run.on && gap <= s_.maxLapMs) count(past.laps, gap, !doubt && !run.doubt);
        else past.laps.cut();
        run.on = true;
        run.doubt = doubt;
        run.lastMs = p.ms;
    }
    if (round) {
        line = Line{};
        InRound& r = rounds_[p.seat];
        if (!r.any || r.startMs != round->startMs) {
            r = InRound{};
            r.any = true;
            r.startMs = round->startMs;
        }
        bool clockOnly = !r.in && round->holeshot;
        uint32_t t = p.ms - (r.in ? r.lastMs : r.startMs);
        if (r.done || (!clockOnly && t < round->minLapDs * 100u)) return;
        if (!clockOnly) count(r.laps, t, !doubt && !r.doubt);
        r.in = true;
        r.doubt = doubt;
        r.lastMs = p.ms;
        r.done = over(*round, r.laps.n, p.ms);
    }
    uint32_t local;
    if (!line.lap || !link.toLocalMs(p.ms, &local) || (int32_t)(nowMs - local) > (int32_t)kLateMs) return;
    show(seat.pilot, line, false);
}

// Nothing, if of what the pilot has chosen there is nothing.
void Goggles::show(int pilot, const Line& line, bool test) {
    char text[kTextLen + 1];
    lineText(shows_[pilot], line, text);
    if (!text[0]) return;
    Screen& s = screens_[pilot];
    s.line = line;
    s.test = test;
    s.sends = kSends;
    s.shown = s.heard = s.clear = false;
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
            s.clear = true;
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
        char text[kTextLen + 1] = "";   // also when nothing is chosen any more
        if (!s.clear) lineText(shows_[i], s.line, text);
        *n = frame(s_.row, text, out, kMaxFrame);
        *to = s_.pilots[i].uid;
        if (text[0] && !s.shown) {
            s.shown = true, s.shownMs = nowMs;
            if (!s.test) s.sent = s.line, s.haveSent = true, s.sentMs = nowMs;
        }
        --s.sends;
        last_ = (int)i, lastOfText_ = text[0] && !s.sends;
        s.round = round;
        s.haveRound = true;
        return *n > 0;
    }
    return false;
}

}  // namespace goggles
