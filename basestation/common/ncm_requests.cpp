#include "ncm_requests.h"

#include <string.h>

namespace ncm {

bool setCapabilities(uint8_t* d, size_t len) {
    for (size_t at = 0; at + 2 <= len && d[at] >= 2; at += d[at])
        if (d[at] == 6 && at + 6 <= len && d[at + 1] == 0x24 && d[at + 2] == 0x1A) {
            d[at + 5] = kCapabilities;
            return true;
        }
    return false;
}

Requests::Answer Requests::setup(bool toHost, uint8_t request, uint16_t length) {
    constexpr uint8_t kSetPacketFilter = 0x43, kGetInputSize = 0x85, kSetInputSize = 0x86;
    switch (request) {
    case kSetPacketFilter:   // every frame here is for the computer: nothing to leave out
        return {toHost || length ? Answer::Refuse : Answer::Done};
    case kGetInputSize:
        if (!toHost || length < 4) return {Answer::Refuse};
        memset(buf_, 0, sizeof buf_);   // no limit to the frames in a block
        for (int i = 0; i < 4; ++i) buf_[i] = (uint8_t)(size_ >> 8 * i);
        return {Answer::Send, buf_, (uint16_t)(length < 8 ? 4 : 8)};
    case kSetInputSize:
        if (toHost || (length != 4 && length != 8)) return {Answer::Refuse};
        return {Answer::Receive, buf_, length};
    }
    return {Answer::Pass};
}

bool Requests::received() {
    uint32_t asked = 0;
    for (int i = 0; i < 4; ++i) asked |= (uint32_t)buf_[i] << 8 * i;
    if (asked < kLeast) return false;
    size_ = asked < most_ ? asked : most_;
    return true;
}

}  // namespace ncm
