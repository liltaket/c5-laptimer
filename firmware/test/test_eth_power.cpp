// The W5500 PHY's power policy (src/eth_power.h).
#include <stdio.h>

#include "eth_power.h"

static int checks, fails;
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
        }                                                           \
    } while (0)

using ethpower::kAsleepUs;
using ethpower::kNoLinkUs;
using ethpower::kProbeUs;
constexpr int64_t kS = 1000000;

// Runs the policy in half-second steps (the watch task's) from `from` to
// `to`, and returns how long the PHY was powered.
static int64_t run(ethpower::Policy& p, int64_t from, int64_t to, bool battery, bool link) {
    int64_t on = 0;
    for (int64_t t = from; t < to; t += kS / 2)
        if (p.step(t, battery, link)) on += kS / 2;
    return on;
}

static void outsidePower() {
    ethpower::Policy p;
    CHECK(run(p, 0, 3600 * kS, false, false) == 3600 * kS);   // never powered down without a link
    CHECK(p.probes() == 0);
}

static void batteryNoCable() {
    ethpower::Policy p;
    CHECK(p.step(0, true, false));
    CHECK(p.step(kNoLinkUs - kS / 2, true, false));   // the boot's grace
    CHECK(!p.step(kNoLinkUs, true, false));
    CHECK(!p.step(kNoLinkUs + kAsleepUs - kS / 2, true, false));
    CHECK(p.step(kNoLinkUs + kAsleepUs, true, false));   // a probe
    CHECK(p.probing() && p.probes() == 1);
    CHECK(p.step(kNoLinkUs + kAsleepUs + kProbeUs - kS / 2, true, false));
    CHECK(!p.step(kNoLinkUs + kAsleepUs + kProbeUs, true, false));
    // Over an hour: powered about kProbeUs in every kAsleepUs + kProbeUs.
    int64_t on = run(p, 120 * kS, 3720 * kS, true, false);
    double share = (double)on / (3600 * kS);
    double expected = (double)kProbeUs / (kAsleepUs + kProbeUs);
    CHECK(share > expected - 0.02 && share < expected + 0.02);
}

static void cableFoundInProbe() {
    ethpower::Policy p;
    run(p, 0, kNoLinkUs + kAsleepUs + kS, true, false);   // into the first probe
    CHECK(p.probing());
    int64_t t = kNoLinkUs + kAsleepUs + 2 * kS;   // the link comes up
    CHECK(run(p, t, t + 600 * kS, true, true) == 600 * kS);   // stays powered while linked
    CHECK(!p.probing());
    t += 600 * kS - kS / 2;   // the last step with the link; then the cable is pulled
    CHECK(p.step(t + kNoLinkUs - kS / 2, true, false));   // the full grace again, not the probe's
    CHECK(!p.step(t + kNoLinkUs, true, false));
}

static void poeReturns() {
    ethpower::Policy p;
    run(p, 0, kNoLinkUs + kS, true, false);   // asleep
    CHECK(!p.step(kNoLinkUs + 2 * kS, true, false));
    CHECK(p.step(kNoLinkUs + 3 * kS, false, false));   // at once, not at the next probe
    CHECK(!p.probing());
    // Back on battery without a cable: the full grace, from leaving outside power.
    int64_t t = kNoLinkUs + 10 * kS;
    CHECK(p.step(t - kS / 2, false, false));   // the last step on outside power
    CHECK(p.step(t, true, false));
    CHECK(p.step(t + kNoLinkUs - kS, true, false));
    CHECK(!p.step(t - kS / 2 + kNoLinkUs, true, false));
}

// Deep sleep: no looks for a cable, and one under way ends at once.
static void deepLooks() {
    using ethpower::kDeepAsleepUs;
    ethpower::Policy p;
    p.step(0, true, false);
    CHECK(!p.step(kNoLinkUs, true, false, kDeepAsleepUs));
    CHECK(!p.step(kNoLinkUs + kDeepAsleepUs - kS, true, false, kDeepAsleepUs));   // no look yet
    CHECK(p.probes() == 0);
    CHECK(p.step(kNoLinkUs + kDeepAsleepUs, true, false, kDeepAsleepUs));   // one look
    CHECK(p.probing() && p.probes() == 1);
    CHECK(!p.step(kNoLinkUs + kDeepAsleepUs + kProbeUs, true, false, kDeepAsleepUs));   // over
    // Back to the usual gap: the next look kAsleepUs after the last one.
    CHECK(!p.step(kNoLinkUs + kDeepAsleepUs + kProbeUs + kAsleepUs - kS, true, false));
    CHECK(p.step(kNoLinkUs + kDeepAsleepUs + kProbeUs + kAsleepUs, true, false));
    CHECK(p.probes() == 2);
    CHECK(p.step(kNoLinkUs + 2 * kDeepAsleepUs, false, false, kDeepAsleepUs));   // PoE still wakes it
}

// Tried again 10 s after the first failure, then ever less often, but always
// again within 10 minutes.
static void retries() {
    ethpower::Retry r;
    int64_t now = 0, last = 0;
    int tries = 0;
    r.failed(now);
    CHECK(!r.due(now) && !r.due(10 * kS - 1) && r.due(10 * kS));
    for (; now < 24 * 3600 * kS; now += kS / 2) {
        if (!r.due(now)) continue;
        CHECK(now - last <= 600 * kS);
        last = now;
        ++tries;
        r.failed(now);
    }
    CHECK(tries > 140 && tries < 155);
}

int main() {
    deepLooks();
    retries();
    outsidePower();
    batteryNoCable();
    cableFoundInProbe();
    poeReturns();
    printf("test_eth_power: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
