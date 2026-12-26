// C5 lap timer board: when a newly uploaded image is kept, when a start
// counts as good, and when the board restarts by itself. No ESP-IDF here, so
// the PC tests run the same code (test/test_boot_policy.cpp); eth.cpp's watch
// task feeds it twice a second and carries out what it returns.
#pragma once

#include <stdint.h>

namespace bootpolicy {

// Online (address and web server up), or timing, this long after boot: the
// start was good, and none has failed any more (kFailedStarts).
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
// So many starts in a row that were not good, all of the same image, and the
// next one is safe mode. One alone may be a dip in the supply.
constexpr unsigned kFailedStarts = 2;
// Safe mode keeps the board reachable, but it does no timing, so it always
// ends by itself, whatever the cable and the network do: in a restart into
// normal mode this long after boot, after it was first online, or after
// somebody last opened /log, /status or /update. A board that keeps failing
// is so long reachable again after each kFailedStarts.
constexpr int64_t kSafeRetryUs = 10LL * 60 * 1000000;
// And so long after boot even if somebody still does. An upload that has begun
// then gets kSafeUploadUs more.
constexpr int64_t kSafeMostUs = 30LL * 60 * 1000000;
constexpr int64_t kSafeUploadUs = 10LL * 60 * 1000000;

struct Inputs {
    int64_t nowUs = 0;           // since boot
    bool safeMode = false;
    bool onTrial = false;        // the running image is a new one, not yet confirmed
    bool updating = false;       // an upload is being received: no restart now
    int64_t firstLinkUs = 0;     // when the Ethernet link first came up; 0: not yet
    bool online = false;
    int64_t firstOnlineUs = 0;   // 0: not yet
    int64_t lastUseUs = 0;       // when somebody last opened one of the board's own pages; 0: never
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

// How a start goes. failed: the starts in a row before it that never got good,
// the last of them with failedImage. An image on trial that crashed is replaced
// by the one before it, which has not failed: that one starts normally.
struct Start {
    bool safe;
    unsigned failed;   // for the next start, if this one does not get good
};
inline Start start(unsigned failed, uint32_t failedImage, uint32_t image) {
    if (failedImage != image) failed = 0;
    return failed >= kFailedStarts ? Start{true, 0} : Start{false, failed + 1};
}

}  // namespace bootpolicy
