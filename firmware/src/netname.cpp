// The timer's network name: answers mDNS queries for <name>.local with its
// IPv4 address, and announces it when the address or the name changes.
//
// A minimal responder (RFC 6762), A records only: enough for a browser or
// LiveTime to reach http://<name>.local. No service records and no probing
// for a name already taken: give every timer on a network its own name.
// The messages themselves are built and read in mdns.cpp.
#include <ctype.h>
#include <string.h>

#include "c5lt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace netname {
namespace {

const char* kTag = "netname";
constexpr const char* kDefault = "001";
using mdns::kGroup;
using mdns::kPort;

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
char name[kMaxName + 1] = "001";
uint32_t address;            // network order; 0 = none
volatile bool changed;       // announce (and join the group again)

void copyName(char* out) {
    portENTER_CRITICAL(&lock);
    memcpy(out, name, sizeof name);
    portEXIT_CRITICAL(&lock);
}

void sendTo(int sock, const uint8_t* data, size_t size, uint32_t ipNet, uint16_t port) {
    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = ipNet;
    sendto(sock, data, size, 0, (sockaddr*)&to, sizeof to);
}

void join(int sock, uint32_t ip) {
    ip_mreq m = {};
    m.imr_multiaddr.s_addr = htonl(kGroup);
    m.imr_interface.s_addr = ip;
    setsockopt(sock, IPPROTO_IP, IP_DROP_MEMBERSHIP, &m, sizeof m);   // a new netif: start clean
    if (setsockopt(sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m) != 0)
        ESP_LOGW(kTag, "cannot join the mDNS group");
}

void task(void*) {
    // The network stack starts in eth::begin, after this task: a socket
    // before it panics. An address means the stack is up.
    while (!address) vTaskDelay(pdMS_TO_TICKS(200));
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(kTag, "no socket");
        vTaskDelete(nullptr);
        return;
    }
    int one = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    uint8_t ttl = 255;   // RFC 6762: IP TTL 255
    setsockopt(sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
    sockaddr_in local = {};
    local.sin_family = AF_INET;
    local.sin_port = htons(kPort);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, (sockaddr*)&local, sizeof local) != 0) {
        ESP_LOGE(kTag, "cannot bind port %u", kPort);
        close(sock);
        vTaskDelete(nullptr);
        return;
    }
    timeval tv = {0, 250000};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    static uint8_t in[512], out[mdns::kMaxAnswer];
    char n[kMaxName + 1];
    int announcesLeft = 0;
    TickType_t nextAnnounce = 0;
    for (;;) {
        uint32_t ip = address;
        if (changed && ip) {
            changed = false;
            join(sock, ip);
            announcesLeft = 3;   // RFC 6762: at least two, a second apart
            nextAnnounce = xTaskGetTickCount();
        }
        copyName(n);
        if (announcesLeft && ip && (int32_t)(xTaskGetTickCount() - nextAnnounce) >= 0) {
            sendTo(sock, out, mdns::buildAnswer(out, n, ip, 0, false), htonl(kGroup), kPort);
            --announcesLeft;
            nextAnnounce = xTaskGetTickCount() + pdMS_TO_TICKS(1000);
        }

        sockaddr_in from = {};
        socklen_t fromLen = sizeof from;
        int got = recvfrom(sock, in, sizeof in, 0, (sockaddr*)&from, &fromLen);
        if (got <= 0 || !ip) continue;
        const mdns::Asked a = mdns::asked(in, (size_t)got, n);
        if (!a.answer) continue;
        const bool legacy = ntohs(from.sin_port) != kPort;
        size_t len = mdns::buildAnswer(out, n, ip, a.id, legacy);
        if (legacy || a.unicast) sendTo(sock, out, len, from.sin_addr.s_addr, ntohs(from.sin_port));
        else sendTo(sock, out, len, htonl(kGroup), kPort);
    }
}

}  // namespace

bool valid(const char* n) { return mdns::validName(n); }

void begin() {
    char stored[kMaxName + 1] = {};
    size_t size = sizeof stored;
    nvs_handle_t h;
    nvs_flash_init();   // also in safe mode, before the radio sets it up
    if (nvs_open("net", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_str(h, "name", stored, &size) == ESP_OK && valid(stored)) strcpy(name, stored);
        nvs_close(h);
    }
    if (!valid(name)) strcpy(name, kDefault);
    xTaskCreate(task, "mdns", 3072, nullptr, c5lt::kWebPriority, nullptr);
}

void get(char* out) { copyName(out); }

bool set(const char* requested) {
    char n[kMaxName + 1] = {};
    size_t len = strlen(requested);
    if (len > kMaxName) return false;
    for (size_t i = 0; i < len; ++i) n[i] = (char)tolower((unsigned char)requested[i]);
    if (!valid(n)) return false;
    nvs_handle_t h;
    if (nvs_open("net", NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_str(h, "name", n) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (!ok) return false;
    portENTER_CRITICAL(&lock);
    strcpy(name, n);
    portEXIT_CRITICAL(&lock);
    changed = true;   // the DHCP hostname follows at the next link change or start
    ESP_LOGW(kTag, "name %s.local", n);
    return true;
}

void setAddress(uint32_t ipNetworkOrder) {
    address = ipNetworkOrder;
    changed = true;
}

}  // namespace netname
