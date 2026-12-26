#include "boot_policy.h"

namespace bootpolicy {

Decision decide(const Inputs& in) {
    Decision d;
    // Safe mode only shows that Ethernet and the web server work, not the
    // timer, so a new image is never confirmed there: it gets the same trial
    // as anywhere else and goes back to the image that last ran normally.
    if (!in.safeMode) {
        d.confirm = (in.online || in.linkConfirmed) && in.onTrial;
        d.markGood = (in.online || in.timing) && in.nowUs >= kGoodAfterUs;
    }
    if (in.updating && !(in.safeMode && in.nowUs >= kSafeMostUs + kSafeUploadUs)) return d;
    if (in.onTrial && !d.confirm) {
        int64_t deadline = kTrialUs;
        if (in.firstLinkUs > 0 && in.firstLinkUs + kTrialAfterLinkUs > deadline)
            deadline = in.firstLinkUs + kTrialAfterLinkUs;
        if (in.nowUs >= deadline) d.restart = Restart::Rollback;
    } else if (in.safeMode) {
        const int64_t from = in.firstOnlineUs > in.lastUseUs ? in.firstOnlineUs : in.lastUseUs;
        if (in.nowUs - from >= kSafeRetryUs || in.nowUs >= kSafeMostUs) d.restart = Restart::Normal;
    }
    return d;
}

}  // namespace bootpolicy
