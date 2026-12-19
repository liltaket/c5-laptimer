#include "direct_dhcp.h"

#include <string.h>

namespace directdhcp {

Action Mode::step(int64_t nowUs, bool linkUp, bool haveLease) {
    if (!linkUp) {
        linkSince_ = 0;
        if (!downSince_) downSince_ = nowUs;
        if (nowUs - downSince_ > kUnpluggedUs && nowUs - switchedAt_ > kSettleUs) {
            other_ = false;   // the next link may be another network
            if (direct_) {
                direct_ = false;
                switchedAt_ = nowUs;
                return Action::LeaveDirect;
            }
        }
        return Action::None;
    }
    downSince_ = 0;
    if (!linkSince_) linkSince_ = nowUs;
    if (direct_) {
        if (other_) {
            direct_ = false;
            switchedAt_ = nowUs;
            linkSince_ = 0;
            return Action::LeaveDirect;
        }
        if (!lastProbe_ || nowUs - lastProbe_ >= kProbeEveryUs) {
            lastProbe_ = nowUs;
            return Action::Probe;
        }
        return Action::None;
    }
    if (haveLease) {
        other_ = true;
        return Action::None;
    }
    if (!other_ && nowUs - linkSince_ > kNoDhcpUs) {
        direct_ = true;
        switchedAt_ = nowUs;
        linkSince_ = 0;
        lastProbe_ = 0;
        return Action::EnterDirect;
    }
    return Action::None;
}

namespace {
constexpr size_t kOptions = 240;   // fixed BOOTP header and the magic cookie
const uint8_t kCookie[4] = {99, 130, 83, 99};
}  // namespace

size_t buildDiscover(uint8_t* out, size_t cap, const uint8_t mac[6], uint32_t xid) {
    if (cap < kDiscoverSize) return 0;
    memset(out, 0, kDiscoverSize);
    out[0] = 1;   // BOOTREQUEST
    out[1] = 1;   // Ethernet
    out[2] = 6;
    for (int i = 0; i < 4; ++i) out[4 + i] = (uint8_t)(xid >> (24 - 8 * i));
    out[10] = 0x80;   // broadcast flag: the answer goes to everyone, us included
    memcpy(out + 28, mac, 6);
    memcpy(out + 236, kCookie, 4);
    uint8_t* o = out + kOptions;
    *o++ = 53;   // message type
    *o++ = 1;
    *o++ = 1;    // DHCPDISCOVER
    *o++ = 255;
    return kDiscoverSize;
}

bool fromOtherServer(const uint8_t* p, size_t n, const uint8_t ours[4]) {
    if (n < kOptions || p[0] != 2 || memcmp(p + 236, kCookie, 4) != 0) return false;   // not a BOOTREPLY
    int type = 0;
    const uint8_t* server = nullptr;
    for (size_t i = kOptions; i < n;) {
        uint8_t code = p[i];
        if (code == 255) break;
        if (code == 0) {
            ++i;
            continue;
        }
        if (i + 1 >= n || i + 2 + p[i + 1] > n) break;   // truncated
        uint8_t len = p[i + 1];
        if (code == 53 && len == 1) type = p[i + 2];
        if (code == 54 && len == 4) server = p + i + 2;
        i += 2 + len;
    }
    if (type != 2 && type != 5 && type != 6) return false;   // OFFER, ACK, NAK
    if (!server) server = p + 20;   // siaddr
    static const uint8_t kNone[4] = {0, 0, 0, 0};
    return memcmp(server, ours, 4) != 0 && memcmp(server, kNone, 4) != 0;
}

}  // namespace directdhcp
