// A course of two to five timers over real links, with everything going wrong
// at random: a timer falls silent or restarts, packets get lost, another timer
// is made the lap timer in the middle. Drones fly it all the while.
//
// test_rough_board [flights] [first]
//
// A lap told is one that was flown, and a stretch that is told as right is as
// long as it was; and once all is quiet again, no lap and no stretch is missing,
// but for those of a channel that is not known.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#include "course_board.h"
#include "link_air.h"

namespace {

unsigned long checks = 0, fails = 0;
unsigned flight;
void check(bool ok, const char* what, long a = 0, long b = 0) {
    ++checks;
    if (ok) return;
    if (++fails <= 20) printf("FAIL flight %u: %s (%ld, %ld)\n", flight, what, a, b);
}

struct Random {
    uint32_t x;
    uint32_t next() { return x ^= x << 13, x ^= x >> 17, x ^= x << 5; }
    uint32_t below(uint32_t n) { return next() % n; }
};

struct Store : course::Board::Keep {
    void* take(size_t n) override { return malloc(n); }
    void give(void* p) override { free(p); }
    const char* save(const char*) override { return nullptr; }
};

constexpr unsigned kDrones = 3;
struct Flown {
    unsigned timer, seat;
    uint32_t at, ms;   // on the base station's clock, and on the timer's
    uint16_t boot;
};

struct Gate {
    uint32_t id;
    std::unique_ptr<Timer> timer, before;
    std::unique_ptr<Air> air;
    uint16_t boot;
};

void run(unsigned n) {
    Random r{n * 2654435761u + 7};
    for (int i = 0; i < 8; ++i) r.next();
    const unsigned timers = 2 + r.below(4);
    std::vector<Gate> gates(timers);
    auto start = [&](Gate& g) {
        g.before = std::move(g.timer);
        g.timer = std::make_unique<Timer>(++g.boot);
        for (unsigned s = 0; s < kDrones; ++s) g.timer->state.slots[s].on = true;
        g.timer->state.seatsOn = (1 << kDrones) - 1;
        g.air->timer = g.timer.get();
        // Now and then its clock is about to go round.
        g.air->clockMs = r.below(4) ? 500 - g.air->now + r.below(100000) : (uint32_t)-(int32_t)(g.air->now + r.below(200000));
    };
    for (unsigned i = 0; i < timers; ++i) {
        gates[i].id = 0x1A2B3C40 + i;
        gates[i].boot = (uint16_t)(100 * i + 100);
        gates[i].air = std::make_unique<Air>(nullptr);
        gates[i].air->link.setRun(77 + i);
        gates[i].air->rnd = r.next() | 1;
        gates[i].air->loss = r.below(3) ? 0 : r.below(20);
        start(gates[i]);
    }
    Store store;
    auto board = std::make_unique<course::Board>(store);
    char out[16384], form[300];
    size_t len;
    auto setCourse = [&](unsigned first) {
        size_t at = (size_t)snprintf(form, sizeof form, "n=%u", timers);
        for (unsigned i = 0; i < timers; ++i) at += (size_t)snprintf(form + at, sizeof form - at, "&id%u=%08lX&m%u=%u", i, (unsigned long)gates[(first + i) % timers].id, i, 20 + i);
        check(board->api("POST", "/api/course", form, out, sizeof out, &len) == 200, "the course");
    };
    unsigned lap = 0;   // the timer that counts the laps
    setCourse(0);

    std::vector<Flown> flown;
    struct Drone {
        unsigned next;
        uint32_t at, stretch;
    } drones[kDrones];
    for (unsigned s = 0; s < kDrones; ++s) drones[s] = {0, 4000 + r.below(6000), 0};
    uint32_t now = gates[0].air->now;
    auto step = [&](uint32_t ms) {
        for (uint32_t end = now + ms; now < end; ++now) {
            for (unsigned s = 0; s < kDrones; ++s) {
                Drone& d = drones[s];
                if (now < d.at) continue;
                Gate& g = gates[d.next];
                g.timer->station.addPass((uint8_t)s, now + g.air->clockMs, 1200);
                flown.push_back({d.next, s, now, now + g.air->clockMs, g.boot});
                d.next = (d.next + 1) % timers;
                d.at = now + 5200 / timers + 400 + r.below(3000);
            }
            for (Gate& g : gates) g.air->run(1);
            board->follow(gates[lap].air->link, gates[lap].id, 4000, 60000, now);
            for (unsigned i = 0; i < timers; ++i)
                if (i != lap) board->followOther(gates[i].air->link, gates[i].id, now);
        }
    };
    // All laps told, against those flown. sure: of the last ones none may be missing.
    auto look = [&](bool sure) {
        // Of the lap timer's start that the answer is about.
        check(board->api("GET", "/api/splits", "", out, sizeof out, &len) == 200, "the answer");
        const char* of = strstr(out, "\"boot\":");
        const unsigned boot = of ? (unsigned)atoi(of + 7) : 0;
        std::vector<Flown> mine;
        for (const Flown& f : flown)
            if (f.boot == boot) mine.push_back(f);
        auto find = [&](unsigned seat, uint32_t ms) {
            for (size_t i = 0; i < mine.size(); ++i)
                if (mine[i].seat == seat && mine[i].ms == ms) return (long)i;
            return -1l;
        };
        std::vector<uint32_t> seen;   // the ends of laps told in full
        for (unsigned long since = 0;;) {
            snprintf(form, sizeof form, "since=%lu", since);
            check(board->api("GET", "/api/splits", form, out, sizeof out, &len) == 200 && len < sizeof out, "the answer", (long)len);
            const char* p = strstr(out, "\"laps\":[");
            const char* best = strstr(out, "\"next\":");
            while (p && (p = strstr(p, "{\"n\":")) && p < best) {
                unsigned long no, startMs, endMs, to;
                unsigned seat, mhz;
                int k = 0;
                const bool ok = sscanf(p, "{\"n\":%lu,\"seat\":%u,\"mhz\":%u,\"start\":%lu%n", &no, &seat, &mhz, &startMs, &k) == 4;
                check(ok, "a lap's text");
                if (!ok) return;
                p += k;
                if (!strncmp(p, ",\"gone\"", 7)) continue;
                const long a = find(seat, (uint32_t)startMs);
                check(a >= 0, "a lap from a pass nobody flew", seat, (long)startMs);
                if (sscanf(p, ",\"end\":%lu,\"to\":%lu", &endMs, &to) != 2) continue;   // being flown
                const long b = find(seat, (uint32_t)endMs);
                check(b > a, "a lap to a pass nobody flew", seat, (long)endMs);
                if (a < 0 || b < 0) continue;
                // Its stretches: the passes at the others in between, in order.
                const char* legs = strstr(p, "\"legs\":[");
                std::vector<uint32_t> times{mine[(size_t)a].at};
                std::vector<unsigned> at{lap};
                std::vector<bool> there{true};   // still at its timer, which has not restarted since
                for (const Flown& f : flown)
                    if (f.seat == seat && f.at > mine[(size_t)a].at && f.at < mine[(size_t)b].at) times.push_back(f.at), at.push_back(f.timer), there.push_back(f.boot == gates[f.timer].boot);
                times.push_back(mine[(size_t)b].at), at.push_back(lap), there.push_back(true);
                bool whole = times.size() == timers + 1, all = true;
                bool unknown = false;   // flown just after a timer's restart, before its channels were read
                for (unsigned i = 0; whole && i <= timers; ++i) whole = at[i] == (lap + i) % timers;
                p = legs + 8;
                for (unsigned i = 0; i < timers; ++i) {
                    p = strchr(p, '{');
                    unsigned long ms;
                    char sureText[6] = "";
                    if (sscanf(p, "{\"ms\":%lu,\"sure\":%5[a-z]", &ms, sureText) == 2) {
                        check(whole, "a stretch of a lap that was not flown so", (long)i, (long)ms);
                        if (whole) check(labs((long)ms - (long)(times[i + 1] - times[i])) <= 25, "a stretch of another length", (long)ms, (long)(times[i + 1] - times[i]));
                    } else {
                        all = false;
                        unknown |= !strncmp(p, "{\"why\":\"unknown\"", 16);
                        if (whole && !strncmp(p, "{\"why\":\"none\"", 13)) check(!there[i] || !there[i + 1], "said not to have been flown past", (long)i, seat);
                    }
                    p = strchr(p, '}') + 1;
                }
                for (unsigned i = 0; whole && i <= timers; ++i) all |= !there[i];   // lost with the timer's restart
                if (all || unknown) seen.push_back(mine[(size_t)b].at * 8 + seat);
            }
            const char* next = strstr(out, "\"next\":");
            unsigned long to = 0;
            char more[6] = "";
            check(next && sscanf(next, "\"next\":%lu,\"more\":%5[a-z]", &to, more) == 2, "the end of the answer");
            if (!strcmp(more, "true")) check(to > since, "an answer that goes nowhere", (long)to, (long)since);
            if (strcmp(more, "true") || to <= since) break;
            since = to;
        }
        if (!sure) return;
        check(boot == gates[lap].boot, "the lap timer is not followed", boot, gates[lap].boot);
        unsigned want = 0;
        for (unsigned s = 0; s < kDrones; ++s) {
            uint32_t from = 0;
            for (const Flown& f : mine) {
                if (f.seat != s) continue;
                if (from && f.at + 5000 < now && now - f.at < 150000) {
                    ++want;
                    bool have = false;
                    for (uint32_t v : seen) have |= v == f.at * 8 + s;
                    check(have, "a lap or a stretch is missing", s, (long)f.at);
                }
                from = f.at;
            }
        }
        check(want > 0, "nothing flown in the quiet");
    };

    step(15000);
    for (unsigned i = 0; i < 12; ++i) {
        const unsigned who = r.below(timers);
        switch (r.below(5)) {
        case 0:
        case 1:   // one is silent
            gates[who].air->loseDown = true;
            step(1000 + r.below(r.below(3) ? 15000 : 70000));
            gates[who].air->loseDown = false;
            break;
        case 2:
            start(gates[who]);
            step(r.below(5000));
            break;
        case 3:   // another one counts the laps; the page puts it first on the course a moment later
            lap = who;
            step(150 + r.below(1000));
            setCourse(lap);
            break;
        case 4:
            gates[who].air->loseUpEvery = 2 + r.below(3);
            step(r.below(20000));
            gates[who].air->loseUpEvery = 0;
            break;
        }
        look(false);
        step(r.below(12000));
        look(false);
    }
    for (Gate& g : gates) g.air->loss = 0;
    step(8000);
    step(60000);
    look(true);
}

}  // namespace

int main(int argc, char** argv) {
    const unsigned flights = argc > 1 ? (unsigned)atoi(argv[1]) : 6, first = argc > 2 ? (unsigned)atoi(argv[2]) : 1;
    for (flight = first; flight < first + flights; ++flight) run(flight);
    printf("test_rough_board: %lu checks, %lu failed\n", checks, fails);
    return fails != 0;
}
