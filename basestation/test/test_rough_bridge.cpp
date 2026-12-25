// The scoring program's passes with everything between it and the timer going
// wrong at random: its connection drops or it stops reading, the radio link is
// gone, the base station or the timer restarts. Each pass reaches it once, in
// order and at its own time, or is counted as lost.
//
// test_rough_bridge [sessions] [first]: a session is ten minutes.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <memory>

#include "bridge_end.h"

namespace {

unsigned long checks = 0, fails = 0;
unsigned session;
void check(bool ok, const char* what, long a = 0, long b = 0) {
    ++checks;
    if (ok) return;
    if (++fails <= 20) printf("FAIL session %u: %s (%ld, %ld)\n", session, what, a, b);
}

struct Random {
    uint32_t x;
    uint32_t next() { return x ^= x << 13, x ^= x >> 17, x ^= x << 5; }
    uint32_t below(uint32_t n) { return next() % n; }
};

struct Made {
    uint32_t ms;        // on the program's side of things: Air::now
    uint16_t boot, id;
    bool got = false;
    bool unknown = false;   // not the program's, or nobody is left who knows that there was one
    bool noTime = false;    // from two starts of the timer ago
    bool dropped = false;   // 256 newer ones came before it did: that is all the timer and the base station keep
    bool judged = false;
};

struct Totals {
    unsigned long made = 0, got = 0, said = 0, unknown = 0;
} totals;

void run(unsigned n) {
    Random r{n * 2654435761u + 1};
    for (int i = 0; i < 8; ++i) r.next();
    uint16_t boot = 100;
    auto timer = std::make_unique<Timer>(boot);
    std::unique_ptr<Timer> before;   // a reply of it may be on the air
    unsigned passes = 0;             // of this start
    auto air = std::make_unique<Air>(timer.get());
    air->loss = r.below(3) ? 0 : 5 + r.below(20);
    air->rnd = r.next() | 1;
    auto end = std::make_unique<Bridge>(air->now);
    std::vector<Made> made;
    uint32_t connectMs = 0;
    unsigned long said = 0;
    uint32_t seatMs[8] = {};
    size_t read = 0;   // of what this Bridge got
    long last = -1;
    bool firstOne = true;   // the program that connects next is the first the base station knows of
    const unsigned pace = 200 + r.below(3000);
    const bool restarts = r.below(2), cuts = restarts && !r.below(3);

    auto take = [&] {
        std::vector<Bridge::Got> got = end->passes();
        for (; read < got.size(); ++read) {
            const Bridge::Got& g = got[read];
            const long at = (long)g.peak / 4 - 1;
            if (at < 0 || at >= (long)made.size()) return check(false, "a pass nobody made", at);
            check(!made[at].got, "a pass twice", at);
            check(at > last, "a pass out of order", at, last);
            const double want = 3600e6 + (double)(int32_t)(made[at].ms - end->startMs) * 1000;
            check(fabs((double)g.us - want) < 100000, "a pass at another time", at, (long)(((double)g.us - want) / 1000));
            made[at].got = true;
            last = at;
        }
    };
    auto connect = [&] {
        if (end->connected) return;
        connectMs = air->now;
        if (firstOne)   // what was made before it is not its
            for (Made& m : made) m.unknown |= !m.got;
        firstOne = false;
        end->open(air->now);
    };
    auto step = [&](uint32_t ms) {
        for (uint32_t i = 0; i < ms; ++i) {
            if (made.size() < 65000 && !r.below(pace)) {
                const unsigned seat = r.below(8);
                if (air->now - seatMs[seat] > 1500) {
                    seatMs[seat] = air->now;
                    made.push_back({air->now, boot, (uint16_t)++passes});
                    if (made.size() > 256) made[made.size() - 257].dropped = !made[made.size() - 257].got;
                    timer->station.addPass((uint8_t)seat, air->now + air->clockMs, (uint16_t)(made.size() * 4));   // readings are multiples of 4
                }
            }
            end->run(*air, 1);
        }
    };
    // All is well for long enough: what was made up to now is with the program,
    // or it had to be lost.
    auto judge = [&] {
        const size_t upTo = made.size();
        for (unsigned i = 0, calm = 0; i < 90000 && calm < 3000; ++i) {
            step(1);
            calm = air->link.linkUp(air->now) && !timer->station.waiting() && !end->port.box.stats().pending ? calm + 1 : 0;
        }
        take();
        for (size_t i = 0; i < upTo; ++i) {
            Made& m = made[i];
            const bool old = (int32_t)(connectMs - m.ms) > (int32_t)bridge::kMissedMs - 200;
            if (!m.got && !m.judged) check(m.unknown || m.noTime || m.dropped || old, "a pass lost that could be had", (long)i, (long)m.ms);
            m.judged = true;
        }
    };
    auto restartBase = [&](bool power) {
        take();
        said += end->feed.lost() + end->port.box.stats().expired;
        for (Made& m : made)
            if (!m.got && m.boot != boot) m.unknown = true;
        firstOne |= power;
        const bridge::Mark mark = end->mark();
        auto next = std::make_unique<Air>(timer.get());
        next->now = air->now;
        next->clockMs = air->clockMs;
        next->loss = air->loss;
        next->rnd = r.next() | 1;
        air = std::move(next);
        end = std::make_unique<Bridge>(air->now);
        if (!power) end->feed.resume(mark);
        read = 0;
    };
    auto restartTimer = [&] {
        take();
        const base::StoredPass* p = air->link.pass(air->link.passCount());
        for (Made& m : made) {
            if (m.boot == boot && (!p || p->boot != boot || m.id > p->id)) m.unknown = true;
            if (m.boot != boot) m.noTime = true;
        }
        before = std::move(timer);
        timer = std::make_unique<Timer>(++boot);
        passes = 0;
        air->timer = timer.get();
        air->clockMs = 300 - air->now;
    };

    step(1500);
    connect();
    while (air->now < 600000) {
        step(500 + r.below(20000));
        take();
        if (r.below(3)) judge();
        switch (r.below(restarts ? 7 : 4)) {
        case 0:   // the connection drops; now and then for longer than passes are kept for
            end->close();
            step(r.below(4) ? r.below(50000) : 60000 + r.below(60000));
            break;
        case 1:   // the radio link is gone
            air->loseDown = true;
            step(r.below(6) ? r.below(30000) : 60000 + r.below(60000));
            break;
        case 2:   // the program reads nothing
            end->reads = false;
            step(r.below(2500));
            if (r.below(2)) end->close();
            break;
        case 3:   // both
            air->loseDown = r.below(2);
            end->reads = false;
            step(r.below(1000));
            end->close();
            step(r.below(40000));
            break;
        case 4:
        case 5:
            end->reads = r.below(2);
            step(r.below(1500));
            restartBase(cuts && !r.below(3));
            step(r.below(20000));
            break;
        case 6:
            if (r.below(2)) end->close();
            restartTimer();
            step(r.below(15000));
            break;
        }
        air->loseDown = false;
        end->reads = true;
        connect();
    }
    air->loss = 0;
    judge();
    judge();
    said += end->feed.lost() + end->port.box.stats().expired;
    check(!end->drops, "the program was dropped", end->drops);
    long got = 0, unknown = 0;
    size_t known = made.size();
    while (known && !made[known - 1].judged) --known;   // the last ones may be on their way
    for (size_t i = 0; i < known; ++i) got += made[i].got, unknown += !made[i].got && made[i].unknown;
    const long unsaid = (long)known - got - (long)said;
    check(unsaid >= 0, "more said to be lost than were", unsaid);
    check(unsaid <= unknown, "a pass lost without a word", unsaid, unknown);
    totals.made += known, totals.got += (unsigned long)got, totals.said += said, totals.unknown += (unsigned long)unknown;
}

}  // namespace

int main(int argc, char** argv) {
    const unsigned sessions = argc > 1 ? (unsigned)atoi(argv[1]) : 48, first = argc > 2 ? (unsigned)atoi(argv[2]) : 1;
    for (session = first; session < first + sessions; ++session) run(session);
    printf("test_rough_bridge: %u sessions, %lu passes: %lu reached the program, %lu counted as lost, at most %lu not its or gone with a restart\n",
           sessions, totals.made, totals.got, totals.said, totals.unknown);
    printf("test_rough_bridge: %lu checks, %lu failed\n", checks, fails);
    return fails != 0;
}
