// The LapRF bridge's rules (common/laprf_bridge.h): the client's passes, and
// when the timer hears of its race.
#include <stdio.h>

#include "laprf_bridge.h"

static int checks, fails;
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
        }                                                           \
    } while (0)

// Passes made since the client connected, however late they come; none
// from before. Across the clock's wrap too.
static void passes() {
    CHECK(bridge::clientsPass(10000, 10000));
    CHECK(bridge::clientsPass(70000, 10000));   // a minute late, after a link outage
    CHECK(!bridge::clientsPass(9999, 10000));
    CHECK(bridge::clientsPass(5, 0xFFFFFFF0u));
    CHECK(!bridge::clientsPass(0xFFFFFFF0u, 5));
}

// Told on a change and each timer start, again while it runs, never before
// a timer is heard.
static void race() {
    bridge::RaceTeller t;
    CHECK(!t.due(0, 7, 1000));   // nothing to say yet
    CHECK(!t.due(2, 0, 1000));   // no timer heard
    CHECK(t.due(2, 7, 1000));
    t.told(2, 7, 1000);
    CHECK(!t.due(2, 7, 1000 + bridge::kTellRaceAgainMs - 1));
    CHECK(t.due(2, 7, 1000 + bridge::kTellRaceAgainMs));   // again while it runs
    t.told(2, 7, 1000 + bridge::kTellRaceAgainMs);
    CHECK(t.due(2, 8, 32000));   // a timer start: it forgot
    t.told(2, 8, 32000);
    CHECK(t.due(0, 8, 33000));   // the stop
    t.told(0, 8, 33000);
    CHECK(!t.due(0, 8, 33000 + 10 * bridge::kTellRaceAgainMs));   // stopped: nothing more
}

int main() {
    passes();
    race();
    printf("test_laprf_bridge: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
