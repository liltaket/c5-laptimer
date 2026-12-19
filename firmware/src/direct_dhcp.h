// C5 lap timer board: when the timer is the DHCP server for a computer on a
// direct cable, and when it must stop. No ESP-IDF here, so the PC tests run
// the same code (test/test_direct_dhcp.cpp); eth.cpp's watch task feeds it.
//
// With no DHCP answer 15 s after the link came up, the timer takes
// 192.168.4.1 and serves addresses itself. On a real network whose DHCP
// server was only slow that would hand its other devices wrong addresses. So
// while it serves, the timer keeps asking for an address itself: every few
// seconds it broadcasts a DHCPDISCOVER (with the broadcast flag, so any
// answer reaches it) and listens for replies. A reply from any server but
// itself means a real network: it stops serving at once and goes back to
// being a DHCP client. A link where another server has been heard (or that
// gave the timer a lease) is never served on again until the cable has been
// out for a few seconds.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace directdhcp {

constexpr int64_t kNoDhcpUs = 15LL * 1000000;     // link up this long without a lease: serve
constexpr int64_t kUnpluggedUs = 3LL * 1000000;   // link down this long: the cable is out
constexpr int64_t kSettleUs = 10LL * 1000000;     // after a switch the link drops briefly: ignore that
constexpr int64_t kProbeEveryUs = 4LL * 1000000;  // DHCPDISCOVER while serving

enum class Action { None, EnterDirect, LeaveDirect, Probe };

class Mode {
public:
    // Every watch pass. haveLease: an address from a DHCP server (client mode).
    Action step(int64_t nowUs, bool linkUp, bool haveLease);
    // A DHCP reply from another server arrived on this link.
    void otherServer() { other_ = true; }
    bool direct() const { return direct_; }
    bool otherServerSeen() const { return other_; }

private:
    bool direct_ = false, other_ = false;
    int64_t linkSince_ = 0, downSince_ = 0, switchedAt_ = 0, lastProbe_ = 0;
};

// The probe: a DHCPDISCOVER from `mac` (RFC 2131), padded to the 300 bytes
// BOOTP servers expect. Returns its size, 0 if cap is too small.
constexpr size_t kDiscoverSize = 300;
size_t buildDiscover(uint8_t* out, size_t cap, const uint8_t mac[6], uint32_t xid);
// True for a DHCP OFFER, ACK or NAK whose server is not `ours` (the timer's
// own address, a.b.c.d as 4 bytes).
bool fromOtherServer(const uint8_t* packet, size_t size, const uint8_t ours[4]);

}  // namespace directdhcp
