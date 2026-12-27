// What lwIP, the network's own library, has that the base station never uses
// (unused_parts.cpp): IPv6, 16 kB, and asking a network for an address (the
// DHCP client), 6 kB. The base station hands an address out instead, with
// lwIP's DHCP server, and has never had an IPv6 address: nothing in it makes
// one, lwIP makes none without a link-local one to begin with, and timer.local
// says that there is none (firmware/src/mdns.h). All that lwIP did with an
// IPv6 packet from the computer was to look through it and drop it, and to ask
// the first router it heard of for more, with no use for the answer.
//
// What lwIP does call here does what lwIP built without them does. The web
// server still listens with an IPv6 socket, as the Arduino core opens one: the
// socket is for both, and only its address, "any", comes from this part.
// On a PC, with lwIP itself and a network: test/lwip/run.sh.
#include "lwip/dhcp.h"
#include "lwip/dhcp6.h"
#include "lwip/ethip6.h"
#include "lwip/icmp6.h"
#include "lwip/ip6.h"
#include "lwip/ip6_addr.h"
#include "lwip/mld6.h"
#include "lwip/nd6.h"
#include "lwip/pbuf.h"

#include "unused_parts.h"

using unusedParts::refuse;

extern "C" {

// ---------- called ----------
extern const ip_addr_t ip6_addr_any;
const ip_addr_t ip6_addr_any = IPADDR6_INIT(0ul, 0ul, 0ul, 0ul);

// Every IPv6 packet from the computer. The packet is ours to free.
err_t ip6_input(struct pbuf* p, struct netif*) {
    pbuf_free(p);
    return ERR_OK;
}

// When a network comes, goes or gets an address, and by the clock.
void nd6_tmr(void) {}
void nd6_restart_netif(struct netif*) {}
void nd6_cleanup_netif(struct netif*) {}
void nd6_adjust_mld_membership(struct netif*, s8_t, u8_t) {}
void mld6_report_groups(struct netif*) {}
err_t mld6_stop(struct netif*) { return ERR_OK; }
void dhcp6_tmr(void) {}
void dhcp_coarse_tmr(void) {}
void dhcp_network_changed_link_up(struct netif*) {}
void dhcp_cleanup(struct netif*) {}

// A text with an address: with a colon in it, it is none of ours.
int ip6addr_aton(const char*, ip6_addr_t*) { return 0; }

// ---------- only for a network that is asked for an address ----------
err_t dhcp_start(struct netif*) { return refuse(__func__), ERR_VAL; }
err_t dhcp_release(struct netif*) { return refuse(__func__), ERR_VAL; }
void dhcp_stop(struct netif*) { refuse(__func__); }

// ---------- only for an IPv6 address, and there is none ----------
err_t ethip6_output(struct netif*, struct pbuf*, const ip6_addr_t*) { return refuse(__func__), ERR_RTE; }
err_t ip6_output_if(struct pbuf*, const ip6_addr_t*, const ip6_addr_t*, u8_t, u8_t, u8_t, struct netif*) { return refuse(__func__), ERR_RTE; }
err_t ip6_output_if_src(struct pbuf*, const ip6_addr_t*, const ip6_addr_t*, u8_t, u8_t, u8_t, struct netif*) { return refuse(__func__), ERR_RTE; }
struct netif* ip6_route(const ip6_addr_t*, const ip6_addr_t*) { return refuse(__func__), nullptr; }
const ip_addr_t* ip6_select_source_address(struct netif*, const ip6_addr_t*) { return refuse(__func__), nullptr; }
void icmp6_dest_unreach(struct pbuf*, enum icmp6_dur_code) { refuse(__func__); }
void nd6_reachability_hint(const ip6_addr_t*) { refuse(__func__); }
u16_t nd6_get_destination_mtu(const ip6_addr_t*, struct netif* out) { return refuse(__func__), out ? out->mtu : IP6_MIN_MTU_LENGTH; }
err_t mld6_joingroup(const ip6_addr_t*, const ip6_addr_t*) { return refuse(__func__), ERR_VAL; }
err_t mld6_joingroup_netif(struct netif*, const ip6_addr_t*) { return refuse(__func__), ERR_VAL; }
err_t mld6_leavegroup(const ip6_addr_t*, const ip6_addr_t*) { return refuse(__func__), ERR_VAL; }
err_t mld6_leavegroup_netif(struct netif*, const ip6_addr_t*) { return refuse(__func__), ERR_VAL; }
char* ip6addr_ntoa(const ip6_addr_t*) { return refuse(__func__), nullptr; }
char* ip6addr_ntoa_r(const ip6_addr_t*, char*, int) { return refuse(__func__), nullptr; }

}  // extern "C"
