// C5 lap timer board: when a newly uploaded image is kept, when a start
// counts as good, and when the board restarts by itself. No ESP-IDF here, so
// the PC tests run the same code (test/test_boot_policy.cpp); eth.cpp's watch
// task feeds it twice a second and carries out what it returns.
#pragma once

#include <stdint.h>

namespace bootpolicy {

// Online (address and web server up), or timing, this long after boot: the
// start was good, and the next start is a normal one (see c5lt::safeMode).
// Timing counts too: a timer at the gate runs on its battery with no cable,
// and a crash there must not leave it in safe mode, deaf to passes.
constexpr int64_t kGoodAfterUs = 90LL * 1000000;
// A new image goes back to the previous one if it is neither online nor
// kept by the base station over the gate link (ota_proto.h, kCmdOtaConfirm;
// a timer at the gate has no cable) by kTrialUs after boot, or by
// kTrialAfterLinkUs after the Ethernet link first came up, whichever is
// later. A real network took 76 s from boot to an
// address (December 2026), so the old fixed 60 s rolled good images back.
constexpr int64_t kTrialUs = 180LL * 1000000;
constexpr int64_t kTrialAfterLinkUs = 120LL * 1000000;
// Safe mode keeps the board reachable, but it does no timing. Once it has
// been online this long (time to read /log or upload a fix), the board
// restarts into normal mode. If that start fails too, the next run is safe
// mode again, so a board that keeps failing spends at least this long
// reachable each round. With no Ethernet link it cannot be reached, so it
// tries a normal start this long after boot or after the cable went.
constexpr int64_t kSafeRetryUs = 10LL * 60 * 1000000;

struct Inputs {
    int64_t nowUs = 0;           // since boot
    bool safeMode = false;
    bool onTrial = false;        // the running image is a new one, not yet confirmed
    bool updating = false;       // an upload is being received: no restart now
    int64_t firstLinkUs = 0;     // when the Ethernet link first came up; 0: not yet
    int64_t lastLinkUs = 0;      // when the Ethernet link was last up; 0: never
    int64_t onlineSinceUs = 0;   // online without a break since then; 0: not online
    bool timing = false;         // the scan ran since the last call
    bool linkConfirmed = false;  // the base station kept this image over the gate link
};

enum class Restart { None, Rollback, Normal };

struct Decision {
    bool confirm = false;    // keep this image (it is on trial, and online or kept over the link)
    bool markGood = false;   // this start succeeded
    Restart restart = Restart::None;
};

Decision decide(const Inputs& in);

// Whether a start is safe mode. pending: the start before never got good, and
// it ran pendingImage. An image on trial that crashed is replaced by the one
// before it, which has not failed: that one starts normally.
inline bool startSafe(bool pending, uint32_t pendingImage, uint32_t image) { return pending && pendingImage == image; }

}  // namespace bootpolicy
