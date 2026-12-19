#include "boot_policy.h"

namespace bootpolicy {

Decision decide(const Inputs& in) {
    Decision d;
    const bool online = in.onlineSinceUs > 0;
    // Safe mode only shows that Ethernet and the web server work, not the
    // timer, so a new image is never confirmed there: it gets the same trial
    // as anywhere else and goes back to the image that last ran normally.
    if (!in.safeMode && online) {
        d.confirm = in.onTrial;
        d.markGood = in.nowUs >= kGoodAfterUs;
    }
    if (in.updating) return d;
    if (in.onTrial && !d.confirm) {
        int64_t deadline = kTrialUs;
        if (in.firstLinkUs > 0 && in.firstLinkUs + kTrialAfterLinkUs > deadline)
            deadline = in.firstLinkUs + kTrialAfterLinkUs;
        if (in.nowUs >= deadline) d.restart = Restart::Rollback;
    } else if (in.safeMode && online && in.nowUs - in.onlineSinceUs >= kSafeRetryUs) {
        d.restart = Restart::Normal;
    }
    return d;
}

}  // namespace bootpolicy
