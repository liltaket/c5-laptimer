// The base station's end of the cable, on lwIP: board <tap device>. The web
// server's socket is opened as the Arduino core's NetworkServer opens it, and
// timer.local is the base station's own (firmware/src/mdns_socket.cpp).
// Commands on stdin, a line each: "down" and "up" (the network, as when the
// cable goes and comes), and "end": prints what a stand-in has refused, and
// looks for packets that were never freed.
#include "lwip/sockets.h"
#include "lwip/etharp.h"
#include "lwip/ethip6.h"
#include "lwip/netif.h"
#include "lwip/netifapi.h"
#include "lwip/tcpip.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sanitizer/lsan_interface.h>

#include "mdns_socket.h"

ssize_t osRead(int fd, void* to, size_t n);
ssize_t osWrite(int fd, const void* from, size_t n);
int openTap(const char* name);
#ifdef STAND_INS
#include "unused_parts.h"
#endif

namespace {
int tap = -1;
struct netif net;
ip4_addr_t own, mask;
constexpr char kName[] = "timer";

err_t out(struct netif*, struct pbuf* p) {
    uint8_t frame[1600];
    const size_t n = pbuf_copy_partial(p, frame, sizeof frame, 0);
    return osWrite(tap, frame, n) == (ssize_t)n ? ERR_OK : ERR_IF;
}

err_t init(struct netif* n) {   // as esp_netif's for a network on a cable
    n->name[0] = 'e', n->name[1] = 'n';
    n->output = etharp_output;
    n->output_ip6 = ethip6_output;
    n->linkoutput = out;
    n->mtu = 1500;
    n->hwaddr_len = 6;
    const uint8_t mac[6] = {2, 0x12, 0x34, 0x56, 0x78, 0xab};
    memcpy(n->hwaddr, mac, 6);
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_IGMP | NETIF_FLAG_MLD6 | NETIF_FLAG_LINK_UP;
    return ERR_OK;
}

void fromCable(void*) {
    uint8_t frame[1600];
    for (;;) {
        const ssize_t n = osRead(tap, frame, sizeof frame);
        if (n <= 0) continue;
        struct pbuf* p = pbuf_alloc(PBUF_RAW, (u16_t)n, PBUF_RAM);
        if (!p) continue;
        pbuf_take(p, frame, (u16_t)n);
        if (net.input(p, &net) != ERR_OK) pbuf_free(p);
    }
}

void fail(const char* what) {
    printf("failed: %s\n", what);
    fflush(stdout);
    _Exit(1);
}

// NetworkServer::begin(), accept() and NetworkClient::remoteIP().
void web(void*) {
    const int at = lwip_socket(AF_INET6, SOCK_STREAM, 0);
    int one = 1;
    lwip_setsockopt(at, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in6 all = {};
    all.sin6_family = AF_INET6;
    all.sin6_port = lwip_htons(80);
    if (at < 0 || lwip_bind(at, (sockaddr*)&all, sizeof all) || lwip_listen(at, 4)) fail("the web server's socket");
    for (;;) {
        sockaddr_in6 who = {};
        socklen_t size = sizeof who;
        const int c = lwip_accept(at, (sockaddr*)&who, &size);
        if (c < 0) continue;
        char in[1024];
        int got = 0;
        while (got < (int)sizeof in - 1) {
            const int n = lwip_recv(c, in + got, sizeof in - 1 - got, 0);
            if (n <= 0) break;
            in[got += n] = 0;
            if (strstr(in, "\r\n\r\n")) break;
        }
        sockaddr_in6 peer = {};
        size = sizeof peer;
        lwip_getpeername(c, (sockaddr*)&peer, &size);
        const uint8_t* a = peer.sin6_addr.s6_addr;
        const bool four = peer.sin6_family == AF_INET6 && IN6_IS_ADDR_V4MAPPED(peer.sin6_addr.un.u32_addr);
        char head[200];
        constexpr int kBody = 60000;
        const int h = snprintf(head, sizeof head, "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\nX-From: %s%u.%u.%u.%u\r\n\r\n", kBody,
                               four ? "" : "not-ipv4-", a[12], a[13], a[14], a[15]);
        static char body[kBody];
        memset(body, 'x', sizeof body);
        lwip_send(c, head, h, 0);
        for (int sent = 0; sent < kBody;) {
            const int n = lwip_send(c, body + sent, kBody - sent, 0);
            if (n <= 0) break;
            sent += n;
        }
        lwip_close(c);
    }
}

// local_name.cpp's task, for this one network.
void name(void*) {
    static uint8_t in[512];
    const int sock = mdns::openSocket(250);
    if (sock < 0 || !mdns::join(sock, own.addr)) fail("timer.local's socket");
    const in_addr from4 = {own.addr};
    lwip_setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, &from4, sizeof from4);
    mdns::announce(sock, kName, own.addr);
    for (;;) {
        sockaddr_in from = {};
        socklen_t size = sizeof from;
        const int got = lwip_recvfrom(sock, in, sizeof in, 0, (sockaddr*)&from, &size);
        if (got > 0) mdns::reply(sock, in, (size_t)got, from, kName, own.addr);
    }
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2 || (tap = openTap(argv[1])) < 0) return 2;
    tcpip_init(nullptr, nullptr);
    IP4_ADDR(&own, 192, 168, 7, 1);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    if (netifapi_netif_add(&net, &own, &mask, &own, nullptr, init, tcpip_input) != ERR_OK) fail("the network");
    netifapi_netif_set_default(&net);
    netifapi_netif_set_up(&net);
    sys_thread_new("cable", fromCable, nullptr, 0, 0);
    sys_thread_new("web", web, nullptr, 0, 0);
    sys_thread_new("name", name, nullptr, 0, 0);
    printf("up\n");
    fflush(stdout);
    char line[32];
    while (fgets(line, sizeof line, stdin)) {
        if (!strcmp(line, "down\n")) netifapi_netif_set_down(&net);
        else if (!strcmp(line, "up\n")) netifapi_netif_set_up(&net);
        else break;
        printf("done\n");
        fflush(stdout);
    }
#ifdef STAND_INS
    for (size_t i = 0; unusedParts::called(i); ++i) printf("refused %s\n", unusedParts::called(i));
#endif
    printf("end\n");
    fflush(stdout);
    _Exit(__lsan_do_recoverable_leak_check() ? 1 : 0);
}
