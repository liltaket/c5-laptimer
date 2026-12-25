#include "local_name.h"

#include <Arduino.h>

#include "../../../firmware/src/mdns_socket.h"
#include "esp_netif.h"
#include "own_number.h"

namespace localName {
namespace {

struct Side {
    const char* key;     // esp_netif's
    uint32_t ip = 0;     // while it is up, network order
    uint32_t mask = 0;
    int announce = 0;    // so many left
};

void task(void*) {
    static uint8_t in[512];
    Side sides[] = {{"USB_NCM"}};
    int sock = -1;
    uint32_t lookedMs = 0;
    for (bool first = true;; first = false) {
        if (first || millis() - lookedMs >= 1000) {
            lookedMs = millis();
            if (sock < 0 && (sock = mdns::openSocket(250)) < 0) {
                delay(1000);
                continue;
            }
            for (Side& s : sides) {
                esp_netif_t* n = esp_netif_get_handle_from_ifkey(s.key);
                esp_netif_ip_info_t is = {};
                if (!n || !esp_netif_is_netif_up(n) || esp_netif_get_ip_info(n, &is) != ESP_OK) is = {};
                if (is.ip.addr != s.ip) {
                    s.ip = is.ip.addr, s.mask = is.netmask.addr;
                    if (s.ip && !mdns::join(sock, s.ip)) s.ip = 0;   // again in a second
                    s.announce = s.ip ? 3 : 0;                       // RFC 6762: at least two, a second apart
                }
                if (!s.announce) continue;
                --s.announce;
                const in_addr out = {s.ip};
                setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, &out, sizeof out);
                mdns::announce(sock, ownNumber::names().host, s.ip);
            }
        }
        sockaddr_in from = {};
        socklen_t fromLen = sizeof from;
        const int got = recvfrom(sock, in, sizeof in, 0, (sockaddr*)&from, &fromLen);
        if (got < 0 && errno != EWOULDBLOCK) delay(250);   // the socket fails at once: not all the time
        if (got <= 0) continue;
        for (const Side& s : sides)
            if (s.ip && !((from.sin_addr.s_addr ^ s.ip) & s.mask)) {
                const in_addr out = {s.ip};
                setsockopt(sock, IPPROTO_IP, IP_MULTICAST_IF, &out, sizeof out);
                mdns::reply(sock, in, (size_t)got, from, ownNumber::names().host, s.ip);
            }
    }
}

}  // namespace

bool begin() { return xTaskCreate(task, "name", 3072, nullptr, 1, nullptr) == pdPASS; }

}  // namespace localName
