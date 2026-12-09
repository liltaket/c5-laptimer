// The timer's network name: answers mDNS queries for <name>.local with its
// IPv4 address, and announces it when the address or the name changes.
//
// A minimal responder (RFC 6762), A records only: enough for a browser or
// LiveTime to reach http://<name>.local. No service records and no probing
// for a name already taken: give every timer on a network its own name.
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "c5lt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace netname {
namespace {

const char* kTag = "netname";
constexpr const char* kDefault = "001";
constexpr uint16_t kPort = 5353;
constexpr uint32_t kGroup = 0xE00000FB;   // 224.0.0.251
constexpr uint32_t kTtl = 120;
constexpr uint16_t kTypeA = 1, kTypeAny = 255, kClassIn = 1;
constexpr uint16_t kCacheFlush = 0x8000, kUnicastReply = 0x8000;

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
char name[kMaxName + 1] = "001";
uint32_t address;            // network order; 0 = none
volatile bool changed;       // announce (and join the group again)

void copyName(char* out) {
    portENTER_CRITICAL(&lock);
    memcpy(out, name, sizeof name);
    portEXIT_CRITICAL(&lock);
}

// <name>.local as DNS labels.
size_t encodeName(const char* n, uint8_t* out) {
    size_t len = strlen(n), k = 0;
    out[k++] = (uint8_t)len;
    memcpy(out + k, n, len);
    k += len;
    out[k++] = 5;
    memcpy(out + k, "local", 5);
    k += 5;
    out[k++] = 0;
    return k;
}

void put16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }

// Reads a (possibly compressed) name at *pos into dotted lower case; moves
// *pos past it. False if malformed.
bool readName(const uint8_t* msg, size_t size, size_t* pos, char* out, size_t cap) {
    size_t p = *pos, n = 0;
    bool jumped = false;
    for (int hops = 0; hops < 16; ++hops) {
        if (p >= size) return false;
        uint8_t len = msg[p];
        if ((len & 0xC0) == 0xC0) {
            if (p + 1 >= size) return false;
            if (!jumped) *pos = p + 2;
            jumped = true;
            p = (size_t)(len & 0x3F) << 8 | msg[p + 1];
            continue;
        }
        if (len == 0) {
            if (!jumped) *pos = p + 1;
            out[n] = 0;
            return true;
        }
        if (len > 63 || p + 1 + len > size || n + len + 2 > cap) return false;
        if (n) out[n++] = '.';
        for (size_t i = 0; i < len; ++i) out[n++] = (char)tolower(msg[p + 1 + i]);
        p += 1 + len;
    }
    return false;
}

// A response with our A record. legacy: a one-shot query from a port other
// than 5353, answered with its ID and question, without the cache-flush bit.
size_t buildAnswer(uint8_t* out, const char* n, uint32_t ip, uint16_t id, bool legacy) {
    memset(out, 0, 12);
    put16(out, legacy ? id : 0);
    put16(out + 2, 0x8400);   // response, authoritative
    put16(out + 4, legacy ? 1 : 0);
    put16(out + 6, 1);
    size_t k = 12;
    if (legacy) {
        k += encodeName(n, out + k);
        put16(out + k, kTypeA);
        put16(out + k + 2, kClassIn);
        k += 4;
    }
    k += encodeName(n, out + k);
    put16(out + k, kTypeA);
    put16(out + k + 2, legacy ? kClassIn : (uint16_t)(kClassIn | kCacheFlush));
    out[k + 4] = (uint8_t)(kTtl >> 24);
    out[k + 5] = (uint8_t)(kTtl >> 16);
    out[k + 6] = (uint8_t)(kTtl >> 8);
    out[k + 7] = (uint8_t)kTtl;
    put16(out + k + 8, 4);
    memcpy(out + k + 10, &ip, 4);   // already network order
    return k + 14;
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

    static uint8_t in[512], out[160];
    char n[kMaxName + 1], q[96], want[kMaxName + 8];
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
            sendTo(sock, out, buildAnswer(out, n, ip, 0, false), htonl(kGroup), kPort);
            --announcesLeft;
            nextAnnounce = xTaskGetTickCount() + pdMS_TO_TICKS(1000);
        }

        sockaddr_in from = {};
        socklen_t fromLen = sizeof from;
        int got = recvfrom(sock, in, sizeof in, 0, (sockaddr*)&from, &fromLen);
        if (got < 12 || !ip) continue;
        const size_t size = (size_t)got;
        if (in[2] & 0x80) continue;   // a response, not a query
        snprintf(want, sizeof want, "%s.local", n);
        uint16_t questions = get16(in + 4);
        size_t pos = 12;
        bool answer = false, unicast = false;
        for (uint16_t i = 0; i < questions && pos < size; ++i) {
            if (!readName(in, size, &pos, q, sizeof q) || pos + 4 > size) break;
            uint16_t type = get16(in + pos), cls = get16(in + pos + 2);
            pos += 4;
            if ((type == kTypeA || type == kTypeAny) && (cls & 0x7FFF) == kClassIn && !strcmp(q, want)) {
                answer = true;
                unicast = unicast || (cls & kUnicastReply);
            }
        }
        if (!answer) continue;
        const bool legacy = ntohs(from.sin_port) != kPort;
        size_t len = buildAnswer(out, n, ip, get16(in), legacy);
        if (legacy || unicast) sendTo(sock, out, len, from.sin_addr.s_addr, ntohs(from.sin_port));
        else sendTo(sock, out, len, htonl(kGroup), kPort);
    }
}

}  // namespace

bool valid(const char* n) {
    size_t len = strlen(n);
    if (len < 1 || len > kMaxName || n[0] == '-' || n[len - 1] == '-') return false;
    for (size_t i = 0; i < len; ++i)
        if (!(islower((unsigned char)n[i]) || isdigit((unsigned char)n[i]) || n[i] == '-')) return false;
    return true;
}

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
    xTaskCreate(task, "mdns", 3072, nullptr, c5lt::kTaskPriority, nullptr);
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
