#include "direct_dhcp.h"

#include <string.h>

namespace directdhcp {

Action Mode::step(int64_t nowUs, bool linkUp, bool haveLease, const Listener& heard) {
    if (!linkUp) {
        linkSince_ = 0;
        if (!downSince_) downSince_ = nowUs;
        if (nowUs - downSince_ > kUnpluggedUs && nowUs - switchedAt_ > kSettleUs) {
            other_ = false;   // the next link may be another network
            forget_ = true;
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
    if (heard.server()) other_ = true;
    if (direct_) {
        if (other_ || (early_ && heard.several())) {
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
    const int64_t waited = nowUs - linkSince_;
    if (!other_ && (waited > kNoDhcpUs || (waited > kEarlyUs && heard.aloneAndUnanswered()))) {
        direct_ = true;
        early_ = waited <= kNoDhcpUs;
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
constexpr uint8_t kDiscover = 1, kOffer = 2, kRequest = 3, kAck = 5, kNak = 6;

// A DHCP packet's message type, 0 if it is none, and the server it names (null: none).
uint8_t messageType(const uint8_t* p, size_t n, const uint8_t** server) {
    *server = nullptr;
    if (n < kOptions || memcmp(p + 236, kCookie, 4) != 0) return 0;
    uint8_t type = 0;
    for (size_t i = kOptions; i < n;) {
        const uint8_t code = p[i];
        if (code == 255) break;
        if (code == 0) {
            ++i;
            continue;
        }
        if (i + 1 >= n || i + 2 + p[i + 1] > n) break;   // truncated
        const uint8_t len = p[i + 1];
        if (code == 53 && len == 1) type = p[i + 2];
        if (code == 54 && len == 4) *server = p + i + 2;
        i += 2 + len;
    }
    return type;
}
}  // namespace

void Listener::frame(const uint8_t* p, size_t n, const uint8_t ourMac[6], int64_t nowUs) {
    constexpr size_t kEth = 14;
    if (n < kEth || !memcmp(p + 6, ourMac, 6)) return;
    if (!others_) {
        memcpy(mac_, p + 6, 6);
        others_ = 1;
    } else if (memcmp(mac_, p + 6, 6) != 0) {
        others_ = 2;
    }
    // IPv4, UDP, not a later fragment, to a DHCP server's or client's port.
    if (n < kEth + 20 || p[12] != 0x08 || p[13] != 0x00 || p[kEth] >> 4 != 4 || p[kEth + 9] != 17) return;
    if ((p[kEth + 6] & 0x1F) || p[kEth + 7]) return;
    const size_t udp = kEth + 4 * (p[kEth] & 0x0F);
    if (udp < kEth + 20 || n < udp + 8 || p[udp + 2] != 0) return;
    const uint8_t* dhcp = p + udp + 8;
    const size_t size = n - udp - 8;
    if (p[udp + 3] == 68) {
        server_ |= fromOtherServer(dhcp, size, kOurAddress);
    } else if (p[udp + 3] == 67) {
        const uint8_t* server;
        const uint8_t type = messageType(dhcp, size, &server);
        // A device that takes an address names the server it is from.
        if (type == kRequest && server && memcmp(server, kOurAddress, 4) != 0) server_ = true;
        if (type != kDiscover && type != kRequest) return;
        if (!asked_) askedUs_ = nowUs;
        else if (nowUs - askedUs_ >= kAskAgainUs) askedAgain_ = true;
        asked_ = true;
    }
}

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
    *o++ = kDiscover;
    *o++ = 255;
    return kDiscoverSize;
}

bool fromOtherServer(const uint8_t* p, size_t n, const uint8_t ours[4]) {
    const uint8_t* server;
    const uint8_t type = messageType(p, n, &server);
    if (!type || p[0] != 2 || (type != kOffer && type != kAck && type != kNak)) return false;   // BOOTREPLY
    if (!server) server = p + 20;   // siaddr
    static const uint8_t kNone[4] = {0, 0, 0, 0};
    return memcmp(server, ours, 4) != 0 && memcmp(server, kNone, 4) != 0;
}

}  // namespace directdhcp
