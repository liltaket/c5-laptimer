#include "course_board.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../firmware/src/pairing.h"

namespace course {

namespace {

constexpr unsigned kLapsPerAnswer = 40;

const char* const kWhy[] = {"ok", "flying", "waiting", "none", "several", "order", "start", "unknown"};

struct Json {
    char* out;
    size_t cap, n = 0;
    bool full = false;
    template <typename... A>
    void add(const char* fmt, A... v) {
        const int k = snprintf(out + n, cap - n, fmt, v...);
        if (k < 0 || n + (size_t)k >= cap) full = true;
        else n += (size_t)k;
    }
    void id(uint32_t v) {
        if (v) add("\"%08lX\"", (unsigned long)v);
        else add("%s", "null");
    }
    void hundredths(uint32_t v) { add("%lu.%02lu", (unsigned long)(v / 100), (unsigned long)(v % 100)); }
};

// "120" or "120.5", in decimetres.
bool metres(const char* t, uint32_t* dm) {
    uint32_t v = 0;
    unsigned digits = 0;
    for (; *t >= '0' && *t <= '9' && digits < 5; ++t, ++digits) v = v * 10 + (uint32_t)(*t - '0');
    if (!digits) return false;
    v *= 10;
    if (*t == '.') {
        if (t[1] < '0' || t[1] > '9') return false;
        v += (uint32_t)(t[1] - '0');
        t += 2;
    }
    if (*t || v < 10 || v > kLongest) return false;
    *dm = v;
    return true;
}

// Whether the key is there, however long its value.
bool has(const char* form, const char* key) {
    const size_t n = strlen(key);
    for (const char* p = form; p; p = strchr(p, '&'), p = p ? p + 1 : p)
        if (!strncmp(p, key, n) && p[n] == '=') return true;
    return false;
}

bool idOf(const char* t, uint32_t* id) {
    char* end;
    if (strlen(t) != 8 || strspn(t, "0123456789ABCDEFabcdef") != 8) return false;
    *id = (uint32_t)strtoul(t, &end, 16);
    return *id;
}

}  // namespace

uint16_t offCm(const detect::Common& how, uint16_t peak, uint16_t threshold) {
    constexpr uint16_t k10dB = 640;
    if (how.mode == detect::Mode::Auto) return 176;
    if (how.mode == detect::Mode::Manual && how.drop >= k10dB && peak <= threshold + k10dB) return 280;
    return 0;   // 7 to 35 m; Tuned has not been tried
}

const char* Board::read(const char* form, Course* to) {
    Course c;
    long n;
    if (!form::integer(form, "n", &n) || n < 0 || n == 1 || n > (long)kTimers) return "need n: 2 to 5 timers, or 0 for no course";
    c.n = (unsigned)n;
    for (unsigned i = 0; i < c.n; ++i) {
        Course::Timer& t = c.timers[i];
        char key[16], text[16];
        snprintf(key, sizeof key, "id%u", i);
        if (!form::text(form, key, text, sizeof text)) text[0] = 0;
        if (text[0] ? !idOf(text, &t.id) : i > 0) return "need an id for each timer, as /api/pair has it; only the lap timer may be without";
        snprintf(key, sizeof key, "name%u", i);
        if (has(form, key)) {
            if (!form::text(form, key, t.name, sizeof t.name) || (t.name[0] && !pairing::goodName(t.name)))
                return "a name is 20 bytes at most, without quotes or &";
        }
        snprintf(key, sizeof key, "m%u", i);
        if (has(form, key)) {
            if (!form::text(form, key, text, sizeof text) || (text[0] && !metres(text, &t.dm))) return "metres are 1 to 5000, with one decimal at most";
        }
    }
    if (!c.valid()) return "a timer is on the course once";
    *to = c;
    return nullptr;
}

void Board::write(const Course& c, char out[kText]) {
    out[0] = 0;
    if (!c.n) return;
    size_t n = (size_t)snprintf(out, kText, "\"n=%u", c.n);
    for (unsigned i = 0; i < c.n; ++i) {
        const Course::Timer& t = c.timers[i];
        if (t.id) n += (size_t)snprintf(out + n, kText - n, "&id%u=%08lX", i, (unsigned long)t.id);
        if (t.name[0]) n += (size_t)snprintf(out + n, kText - n, "&name%u=%s", i, t.name);
        if (t.dm) n += (size_t)snprintf(out + n, kText - n, "&m%u=%lu.%lu", i, (unsigned long)(t.dm / 10), (unsigned long)(t.dm % 10));
    }
    snprintf(out + n, kText - n, "\"");
}

bool Board::restore(const char* text, size_t n) {
    char form[kText];
    if (n < 2 || n >= kText || text[0] != '"' || text[n - 1] != '"') return false;
    memcpy(form, text + 1, n - 2);
    form[n - 2] = 0;
    Course c;
    if (read(form, &c)) return false;
    noRoom_ = !splits_.set(c);
    return !noRoom_;
}

const char* Board::change(const char* form) {
    Course c;
    if (const char* why = read(form, &c)) return why;
    char text[kText];
    write(c, text);
    if (c.n && !splits_.reserve()) return "not enough memory for a course now: the laps go on without splits";
    if (const char* why = keep_.save(text)) {
        if (!splits_.course().n) splits_.set(Course());   // gives it back
        return why;
    }
    splits_.set(c);
    noRoom_ = false;
    ++rev_;
    return nullptr;
}

const char* Board::takeOut(const char* form) {
    char list[13 * kOut + 1];
    long boot;
    if (!form::integer(form, "boot", &boot) || !form::text(form, "out", list, sizeof list)) return "need boot, and out: 40 passes at most";
    if (!link_ || boot != boot_) return "the timer has started again";
    Out to[kOut];
    unsigned n = 0;
    for (const char* p = list; *p;) {
        char* end = nullptr;
        const bool good = p[0] >= '0' && p[0] < '0' + (int)kSeats && p[1] == ':' && p[2] >= '0' && p[2] <= '9' && n < kOut;
        const unsigned long long ms = good ? strtoull(p + 2, &end, 10) : 0;
        if (!good || ms > UINT32_MAX || (*end && (*end != ',' || !end[1]))) return "out is seat:ms of 40 passes at most, with commas between";
        to[n++] = {(uint32_t)ms, (uint8_t)(p[0] - '0')};
        p = *end ? end + 1 : end;
    }
    memcpy(out_, to, sizeof *to * n);
    outs_ = n;
    splits_.rulesChanged();
    return nullptr;
}

bool Board::out(const Pass& p) const {
    for (unsigned i = 0; i < outs_; ++i)
        if (out_[i].ms == p.ms && out_[i].seat == p.seat) return true;
    return false;
}

Rules::Part Board::at(uint32_t ms) const {
    Part p;
    p.minLapMs = minLapMs_, p.maxLapMs = maxLapMs_;
    for (unsigned i = 0; i < link_->roundCount(); ++i) {
        const racelogic::Round& r = link_->round(i);
        if ((int32_t)(ms - r.startMs) < 0) break;
        p.no = 2 * r.n;   // after it
        if (r.endMs && (int32_t)(ms - r.endMs) > 0) continue;
        --p.no;
        p.fromMs = r.startMs;
        p.signal = !r.holeshot;
        p.minLapMs = r.minLapDs * 100u, p.maxLapMs = 0;
        break;
    }
    return p;
}

uint32_t Board::rulesSum() const {
    uint32_t h = 2166136261u;
    auto add = [&h](uint32_t v) {
        for (int i = 0; i < 4; ++i, v >>= 8) h = (h ^ (v & 0xFF)) * 16777619u;
    };
    add(minLapMs_), add(maxLapMs_);
    for (unsigned i = 0; i < link_->roundCount(); ++i) {
        const racelogic::Round& r = link_->round(i);
        add(r.n), add(r.startMs), add(r.endMs), add(r.minLapDs * 2u + r.holeshot);
    }
    return h;
}

void Board::follow(const base::Link& link, uint32_t timer, uint32_t minLapMs, uint32_t maxLapMs, uint32_t nowMs) {
    if (lap_.followed && nowMs - lap_.ms < kFollowMs) return;
    lap_.followed = true;
    lap_.ms = nowMs;
    link_ = &link;
    minLapMs_ = minLapMs, maxLapMs_ = maxLapMs;
    if (link.boot() != boot_ || timer != lap_.timer) boot_ = link.boot(), outs_ = 0, lap_.run = 0;
    if (link.passRun() != lap_.run || timer != lap_.timer) {
        lap_.run = link.passRun();
        lap_.timer = timer;
        lap_.how = 0, lap_.howFrom = 1;
        splits_.fresh();
    }
    if (!splits_.course().n) return;
    if (const uint32_t sum = rulesSum(); sum != sum_) sum_ = sum, splits_.rulesChanged();
    tell(lap_, link, 0, nowMs);
    splits_.work();
}

void Board::followOther(const base::Link& link, uint32_t timer, uint32_t nowMs) {
    const Course& c = splits_.course();
    unsigned i = 1;
    while (i < c.n && c.timers[i].id != timer) ++i;
    if (i >= c.n) return;
    Told& t = others_[i - 1];
    if (t.followed && t.timer == timer && nowMs - t.ms < kFollowMs) return;
    uint32_t mine, lap;   // each one's 0 on this clock
    if (!link_ || !link_->toLocalMs(0, &lap) || !link.toLocalMs(0, &mine)) return;
    if (link.passRun() != t.run || timer != t.timer) {
        t = Told();
        t.run = link.passRun();
        t.timer = timer;
        t.starts = splits_.starts();
    }
    t.followed = true;
    t.ms = nowMs;
    tell(t, link, mine - lap, nowMs);
}

void Board::tell(Told& t, const base::Link& link, uint32_t timeMs, uint32_t nowMs) {
    if (splits_.starts() != t.starts) t.starts = splits_.starts(), t.next = 1, t.again = 0;
    if (link.channelsFound() != t.channels) t.channels = link.channelsFound(), t.next = 1;
    const gate::Detect* detect = link.detect();
    const gate::Slot* slots = link.slots();
    if (detect && slots) {
        // What came before the first read is taken as found the same way. After
        // a change nobody can tell which of the passes it was there for.
        uint32_t how = 1 + detect->drop + 256u * (uint32_t)detect->mode;
        if (gate::commonSettings(*detect).mode == detect::Mode::Manual)
            for (unsigned i = 0; i < gate::kSeats; ++i) how = how * 16777619u ^ slots[i].threshold;
        if (!how) how = 1;
        if (t.how && how != t.how) t.howFrom = link.passCount() + 1;
        t.how = how;
        if (t.again && t.again < t.next) t.next = t.again;   // the same passes, now with how far off they are
        t.again = 0;
    }
    for (; slots && t.next <= link.passCount(); ++t.next) {
        const base::StoredPass* s = link.pass(t.next);
        if (!s || s->boot != link.boot() || s->seat >= gate::kSeats) continue;
        if (!link.seatRead(s->seat)) break;   // it has just been changed: its threshold
        Pass p;
        p.timer = t.timer;
        p.id = s->id;
        p.boot = s->boot;
        p.ms = s->ms + timeMs;
        p.mhz = s->mhz;
        p.either = s->either;
        p.seat = s->seat;
        if (!detect) t.again = t.again && t.again < t.next ? t.again : t.next;
        else if (t.next >= t.howFrom) p.offCm = offCm(gate::commonSettings(*detect), s->peak, slots[p.seat].threshold);
        splits_.passed(p);
    }
    uint32_t offset;
    if (t.next > link.passCount() && !link.waiting() && link.heardWithin(nowMs, kFollowMs) && link.toLocalMs(0, &offset) &&
        nowMs - offset > base::kTellMs)
        splits_.heard(t.timer, nowMs - offset - base::kTellMs + timeMs);
}

bool Board::tag(char out[kTag]) const {
    if (!splits_.course().n) return false;
    snprintf(out, kTag, "%lu.%lu", (unsigned long)lap_.run, (unsigned long)splits_.changes());
    return true;
}

int Board::api(const char* method, const char* path, const char* form, char* out, size_t cap, size_t* len) {
    Json j{out, cap};
    const Course& c = splits_.course();
    const bool splits = !strcmp(path, "/api/splits");
    if (!strcmp(method, "POST")) {
        uint32_t named;
        char id[16];
        const bool other = splits && has(form, "timer") && (!form::text(form, "timer", id, sizeof id) || !idOf(id, &named) || named != lap_.timer);
        const char* why = other ? "another timer is in use now" : splits ? takeOut(form) : change(form);
        if (other) j.add("{\"ok\":false,\"error\":\"%s\",\"other_timer\":true,\"timer_id\":\"%08lX\"}", why, (unsigned long)lap_.timer);
        else if (why) j.add("{\"ok\":false,\"error\":\"%s\"}", why);
        else if (splits) j.add("%s", "{\"ok\":true}");
        else j.add("{\"ok\":true,\"rev\":%lu}", (unsigned long)rev_);
        *len = j.n;
        return why ? 400 : 200;
    }
    if (!splits) {
        j.add("{\"ok\":true,\"rev\":%lu,\"max\":%u,\"timers\":[", (unsigned long)rev_, kTimers);
        for (unsigned i = 0; i < c.n; ++i) {
            const Course::Timer& t = c.timers[i];
            j.add("%s{\"id\":", i ? "," : "");
            j.id(t.id);
            j.add(",\"name\":\"%s\",\"m\":", t.name);
            if (t.dm) j.add("%lu.%lu", (unsigned long)(t.dm / 10), (unsigned long)(t.dm % 10));
            else j.add("%s", "null");
            uint32_t ms;
            if (splits_.heardUpTo(i, &ms)) j.add(",\"heard\":%lu}", (unsigned long)ms);
            else j.add("%s", ",\"heard\":null}");
        }
        j.add("%s}", noRoom_ ? "],\"no_room\":true" : "]");
        *len = j.n;
        return j.full ? 500 : 200;
    }
    splits_.work();
    long since = 0;
    if (!form::integer(form, "since", &since) || since < 0 || (uint32_t)since > splits_.changes()) since = 0;
    uint32_t next = (uint32_t)since;
    j.add("{\"ok\":true,\"run\":%lu,\"boot\":%u,\"timer_id\":\"%08lX\",\"course\":%lu,\"laps\":[", (unsigned long)lap_.run, boot_, (unsigned long)lap_.timer, (unsigned long)rev_);
    // Room for the best ones after the laps, and for the lap that is one too many.
    constexpr size_t kLeg = 112, kLapRoom = 160 + kTimers * kLeg, kBestRoom = gate::kSeats * (24 + kTimers * kLeg) + 80;
    const Lap* l = splits_.after(next);
    for (unsigned i = 0; l && i < kLapsPerAnswer && cap - j.n > kLapRoom + kBestRoom; ++i, l = splits_.after(next)) {
        next = l->n;
        j.add("%s{\"n\":%lu,\"seat\":%u,\"mhz\":%u,\"start\":%lu", i ? "," : "", (unsigned long)l->n, l->seat, l->mhz, (unsigned long)l->startMs);
        if (l->gone) {
            j.add("%s", ",\"gone\":true}");
            continue;
        }
        if (l->open) j.add("%s", ",\"end\":null,\"to\":null");
        else j.add(",\"end\":%lu,\"to\":%lu", (unsigned long)l->endMs, (unsigned long)l->to);
        if (l->signal) j.add("%s", ",\"from\":null,\"legs\":[");
        else j.add(",\"from\":%lu,\"legs\":[", (unsigned long)l->from);
        for (unsigned k = 0; k < c.n; ++k) {
            const Leg g = splits_.leg(*l, k);
            if (g.why != Why::Ok) {
                j.add("%s{\"why\":\"%s\"}", k ? "," : "", kWhy[(int)g.why]);
                continue;
            }
            j.add("%s{\"ms\":%lu,\"sure\":%s", k ? "," : "", (unsigned long)g.ms, g.sure ? "true" : "false");
            if (g.speed) {
                j.add("%s", ",\"mps\":"), j.hundredths(g.cmps);
                j.add("%s", ",\"mps_err\":");
                if (g.offCmps) j.hundredths(g.offCmps);
                else j.add("%s", "null");
                j.add(",\"mps_sure\":%s,\"mps_board\":%s", g.speedSure ? "true" : "false", g.board ? "true" : "false");
            }
            j.add("%s", "}");
        }
        j.add("%s", "]}");
    }
    j.add("],\"next\":%lu,\"more\":%s,\"best\":[", (unsigned long)next, l ? "true" : "false");
    const char* sep = "";
    for (unsigned s = 0; s < gate::kSeats; ++s) {
        auto mine = [](void* seat, const Lap& lap) { return lap.seat == *(unsigned*)seat; };
        Best b[kTimers];
        bool any = false;
        for (unsigned k = 0; k < c.n; ++k) b[k] = splits_.best(k, mine, &s), any |= b[k].have;
        if (!any) continue;
        j.add("%s{\"seat\":%u,\"legs\":[", sep, s);
        sep = ",";
        for (unsigned k = 0; k < c.n; ++k) {
            j.add("%s", k ? ",{" : "{");
            if (b[k].have) j.add("\"ms\":%lu,\"ms_start\":%lu", (unsigned long)b[k].ms, (unsigned long)b[k].msStart);
            if (b[k].haveSpeed) j.add("%s", ",\"mps\":"), j.hundredths(b[k].cmps), j.add(",\"mps_start\":%lu", (unsigned long)b[k].cmpsStart);
            j.add("%s", "}");
        }
        j.add("%s", "]}");
    }
    j.add("%s", "]}");
    if (j.full) {
        j = Json{out, cap};
        j.add("%s", "{\"ok\":false,\"error\":\"answer too long\"}");
        *len = j.n;
        return 500;
    }
    *len = j.n;
    return 200;
}

}  // namespace course
