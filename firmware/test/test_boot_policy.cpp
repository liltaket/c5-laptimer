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
    in.online = true;
    Decision d = bootpolicy::decide(in);
    CHECK(!d.confirm);    // not on trial: nothing to keep
    CHECK(!d.markGood);   // too early
    CHECK(d.restart == Restart::None);
    in.nowUs = 90 * kS;
    CHECK(bootpolicy::decide(in).markGood);
    // Offline at 90 s: not good yet.
    in.online = false;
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
    in.online = true;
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
    using bootpolicy::kSafeMostUs;
    using bootpolicy::kSafeRetryUs;
    using bootpolicy::kSafeUploadUs;
    Inputs in;
    in.safeMode = true;
    const auto ends = [&](int64_t us) {
        in.nowUs = us - 1;
        CHECK(bootpolicy::decide(in).restart == Restart::None);
        in.nowUs = us;
        CHECK(bootpolicy::decide(in).restart == Restart::Normal);
    };
    // Never online, with a link or without: nobody can reach it.
    ends(kSafeRetryUs);
    in.firstLinkUs = 5 * kS;
    ends(kSafeRetryUs);
    // From the first time online, whatever the network did since.
    in.online = true;
    in.firstOnlineUs = 76 * kS;
    ends(76 * kS + kSafeRetryUs);
    CHECK(!bootpolicy::decide(in).markGood);   // safe mode says nothing about the timer
    in.online = false;
    ends(76 * kS + kSafeRetryUs);
    // From the last time somebody used it, to the end.
    in.lastUseUs = 500 * kS;
    ends(500 * kS + kSafeRetryUs);
    in.firstOnlineUs = 1700 * kS;
    ends(kSafeMostUs);
    in.lastUseUs = kSafeMostUs - 1;
    ends(kSafeMostUs);
    // Not during an upload, but for one that does not end.
    in.updating = true;
    ends(kSafeMostUs + kSafeUploadUs);
    in.updating = false;
    // Safe mode does no timing: a stray flag marks nothing good.
    in.timing = true;
    CHECK(!bootpolicy::decide(in).markGood);
    // A new image is not kept in safe mode; it gets the normal trial.
    in = at(100);
    in.safeMode = true;
    in.onTrial = true;
    in.online = true;
    in.firstOnlineUs = 10 * kS;
    const Decision d = bootpolicy::decide(in);
    CHECK(!d.confirm);
    CHECK(d.restart == Restart::None);
    in.nowUs = bootpolicy::kTrialUs;
    CHECK(bootpolicy::decide(in).restart == Restart::Rollback);
}

// Safe mode after two failed starts in a row, but not when another image ran
// then: a new one that crashed on trial, replaced by the one before it.
static void whenSafe() {
    bootpolicy::Start s = bootpolicy::start(0, 0, 1);
    CHECK(!s.safe && s.failed == 1);
    s = bootpolicy::start(s.failed, 1, 1);
    CHECK(!s.safe && s.failed == 2);
    CHECK(!bootpolicy::start(s.failed, 2, 1).safe && bootpolicy::start(s.failed, 2, 1).failed == 1);
    s = bootpolicy::start(s.failed, 1, 1);
    CHECK(s.safe && s.failed == 0);
}

// A timer that crashes so long after each normal start stays reachable: safe
// mode comes at each third start, and is the most of its time.
static void crashesEachTime(int64_t afterUs) {
    unsigned failed = 0;
    int64_t safeUs = 0, normalUs = 0, away = 0, longestAway = 0;
    for (int i = 0; i < 300; ++i) {
        const bootpolicy::Start s = bootpolicy::start(failed, 1, 1);
        failed = s.failed;
        CHECK(s.safe == (i % 3 == 2));
        Inputs in;
        in.safeMode = s.safe;
        bool crashed = false;
        while (!crashed) {
            in.nowUs += 500000;
            in.online = in.nowUs >= 8 * kS;
            if (in.online && !in.firstOnlineUs) in.firstOnlineUs = in.nowUs;
            in.timing = !s.safe;
            const Decision d = bootpolicy::decide(in);
            CHECK(!d.markGood);
            if (d.restart != Restart::None) break;
            crashed = !s.safe && in.nowUs >= afterUs;
        }
        CHECK(crashed != s.safe);
        if (s.safe) {
            failed = 0;   // markGood()
            safeUs += in.nowUs - in.firstOnlineUs;
            away = 0;
        } else {
            normalUs += in.nowUs;
            away += in.nowUs;
            if (away > longestAway) longestAway = away;
        }
    }
    CHECK(safeUs >= 100 * bootpolicy::kSafeRetryUs && safeUs > 3 * normalUs);
    CHECK(longestAway <= 2 * bootpolicy::kGoodAfterUs);
}

int main() {
    whenSafe();
    normalStart();
    trial();
    keptOverLink();
    safeMode();
    crashesEachTime(1 * kS);
    crashesEachTime(42 * kS);
    crashesEachTime(89 * kS);
    printf("boot policy: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
