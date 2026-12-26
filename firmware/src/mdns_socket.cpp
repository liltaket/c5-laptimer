#include "mdns_socket.h"

#include "mdns.h"

namespace mdns {
namespace {

void send(int sock, const uint8_t* data, size_t size, uint32_t ip, uint16_t port) {
    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = ip;
    sendto(sock, data, size, 0, (sockaddr*)&to, sizeof to);
}

}  // namespace

int openSocket(uint32_t waitMs) {
    const int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) return -1;
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    uint8_t ttl = 255;   // RFC 6762: IP TTL 255
    setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
    timeval tv = {(time_t)(waitMs / 1000), (suseconds_t)(waitMs % 1000 * 1000)};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    sockaddr_in local = {};
    local.sin_family = AF_INET;
    local.sin_port = htons(kPort);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (sockaddr*)&local, sizeof local) == 0) return sock;
    close(sock);
    return -1;
}

bool join(int sock, uint32_t ip) {
    ip_mreq m = {};
    m.imr_multiaddr.s_addr = htonl(kGroup);
    m.imr_interface.s_addr = ip;
    setsockopt(sock, IPPROTO_IP, IP_DROP_MEMBERSHIP, &m, sizeof m);   // a new netif: start clean
    return setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) == 0;
}

void ask(int sock, const char* name) {
    uint8_t out[kMaxQuery];
    send(sock, out, buildQuery(out, name), htonl(kGroup), kPort);
}

void announce(int sock, const char* name, uint32_t ip) {
    uint8_t out[kMaxAnswer];
    send(sock, out, buildAnswer(out, name, ip, 0, false), htonl(kGroup), kPort);
}

void reply(int sock, const uint8_t* msg, size_t size, const sockaddr_in& from, const char* name, uint32_t ip) {
    const uint16_t port = ntohs(from.sin_port);
    const bool legacy = port != kPort;
    const Asked a = asked(msg, size, name, legacy);
    if (!a.answer) return;
    uint8_t out[kMaxAnswer];
    const size_t n = buildAnswer(out, name, ip, a.id, legacy);
    if (legacy || a.unicast) send(sock, out, n, from.sin_addr.s_addr, port);
    else send(sock, out, n, htonl(kGroup), kPort);
}

}  // namespace mdns
