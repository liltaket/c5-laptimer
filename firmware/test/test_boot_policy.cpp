// The board's boot policy (src/boot_policy.cpp): trial of a new image, good
// start, and the restart out of safe mode.
#include "boot_policy.h"

#include <stdio.h>

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using bootpolicy::Decision;
using bootpolicy::Inputs;
using bootpolicy::Restart;

static constexpr int64_t kS = 1000000;

static Inputs at(int64_t nowS) {
    Inputs in;
    in.nowUs = nowS * kS;
    return in;
}

static void normalStart() {
    Inputs in = at(10);
    CHECK(!bootpolicy::decide(in).markGood);
    in.onlineSinceUs = 5 * kS;
    Decision d = bootpolicy::decide(in);
    CHECK(!d.confirm);    // not on trial: nothing to keep
    CHECK(!d.markGood);   // too early
    CHECK(d.restart == Restart::None);
    in.nowUs = 90 * kS;
    CHECK(bootpolicy::decide(in).markGood);
    // Offline at 90 s: not good yet.
    in.onlineSinceUs = 0;
    CHECK(!bootpolicy::decide(in).markGood);
    // Timing with no network (at the gate on its battery): good too.
    in.timing = true;
    in.nowUs = 89 * kS;
    CHECK(!bootpolicy::decide(in).markGood);
    in.nowUs = 90 * kS;
    CHECK(bootpolicy::decide(in).markGood);
    CHECK(!bootpolicy::decide(in).confirm);
    in.timing = false;
    // Normal mode never restarts by itself, online or not.
    in.nowUs = 3600 * kS;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
}

static void trial() {
    // Online after 76 s (as a real network took): kept, no rollback.
    Inputs in = at(76);
    in.onTrial = true;
    in.firstLinkUs = 61 * kS;
    in.onlineSinceUs = 76 * kS;
    Decision d = bootpolicy::decide(in);
    CHECK(d.confirm);
    CHECK(d.restart == Restart::None);
    // The old 60 s limit is gone: offline at 61 s is still on trial.
    in = at(61);
    in.onTrial = true;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
    // Never online, no link at all: back after 3 minutes.
    in = at(179);
    in.onTrial = true;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
    in.nowUs = bootpolicy::kTrialUs;
    CHECK(bootpolicy::decide(in).restart == Restart::Rollback);
    // A link that came up late gets two minutes from then.
    in.firstLinkUs = 170 * kS;
    in.nowUs = 289 * kS;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
    in.nowUs = 290 * kS;
    CHECK(bootpolicy::decide(in).restart == Restart::Rollback);
    // Not while an upload comes in.
    in.updating = true;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
    // Already kept (by the USB console, say): no rollback.
    in.updating = false;
    in.onTrial = false;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
}

// At the gate, on its battery with no cable: the base station keeps a new
// image over the gate link, or it goes back at the trial's end.
static void keptOverLink() {
    Inputs in = at(30);
    in.onTrial = true;
    in.linkConfirmed = true;
    Decision d = bootpolicy::decide(in);
    CHECK(d.confirm && d.restart == Restart::None && !d.markGood);
    in.linkConfirmed = false;
    in.nowUs = bootpolicy::kTrialUs;
    CHECK(!bootpolicy::decide(in).confirm && bootpolicy::decide(in).restart == Restart::Rollback);
    // Not in safe mode, which does no timing.
    in = at(30);
    in.onTrial = true;
    in.linkConfirmed = true;
    in.safeMode = true;
    CHECK(!bootpolicy::decide(in).confirm);
    // Nothing to keep when not on trial.
    in.safeMode = false;
    in.onTrial = false;
    CHECK(!bootpolicy::decide(in).confirm);
}

static void safeMode() {
    Inputs in = at(30);
    in.safeMode = true;
    in.onlineSinceUs = 20 * kS;
    Decision d = bootpolicy::decide(in);
    CHECK(!d.markGood);   // safe mode says nothing about the timer
    CHECK(d.restart == Restart::None);
    // Online ten minutes: one restart into normal mode.
    in.nowUs = in.onlineSinceUs + bootpolicy::kSafeRetryUs - 1;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
    in.nowUs = in.onlineSinceUs + bootpolicy::kSafeRetryUs;
    CHECK(bootpolicy::decide(in).restart == Restart::Normal);
    // Not during an upload.
    in.updating = true;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
    in.updating = false;
    // Offline with a link: stays (it can be reached once the network is back).
    in.onlineSinceUs = 0;
    in.firstLinkUs = 5 * kS;
    in.lastLinkUs = in.nowUs = 3600 * kS;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
    // The cable pulled again: a normal start ten minutes later.
    in.nowUs = in.lastLinkUs + bootpolicy::kSafeRetryUs - 1;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
    in.nowUs = in.lastLinkUs + bootpolicy::kSafeRetryUs;
    CHECK(bootpolicy::decide(in).restart == Restart::Normal);
    // No link at all (on its battery at the gate): nobody can reach it, so a
    // normal start after ten minutes.
    in.firstLinkUs = in.lastLinkUs = 0;
    in.nowUs = bootpolicy::kSafeRetryUs - 1;
    CHECK(bootpolicy::decide(in).restart == Restart::None);
    in.nowUs = bootpolicy::kSafeRetryUs;
    CHECK(bootpolicy::decide(in).restart == Restart::Normal);
    // Safe mode does no timing: a stray flag marks nothing good.
    in.timing = true;
    CHECK(!bootpolicy::decide(in).markGood);
    in.timing = false;
    // A new image is not kept in safe mode; it gets the normal trial.
    in = at(100);
    in.safeMode = true;
    in.onTrial = true;
    in.onlineSinceUs = 10 * kS;
    d = bootpolicy::decide(in);
    CHECK(!d.confirm);
    CHECK(d.restart == Restart::None);
    in.nowUs = bootpolicy::kTrialUs;
    CHECK(bootpolicy::decide(in).restart == Restart::Rollback);
}

// Safe mode after a failed start, but not when that start was another image:
// a new one that crashed on trial, replaced by the one before it.
static void whenSafe() {
    CHECK(!bootpolicy::startSafe(false, 1, 1));
    CHECK(bootpolicy::startSafe(true, 1, 1));
    CHECK(!bootpolicy::startSafe(true, 2, 1));
}

int main() {
    whenSafe();
    normalStart();
    trial();
    keptOverLink();
    safeMode();
    printf("boot policy: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
