// The timer's network name: answers mDNS queries for <name>.local with its
// IPv4 address, and announces it when the address or the name changes.
//
// A minimal responder (RFC 6762): enough for a browser or LiveTime to reach
// http://<name>.local. No service records and no probing for a name already
// taken: give every timer on a network its own name. Beside it a timer
// answers at timer.local, unless another one on the network does: the address
// for whoever does not know the name.
// The messages themselves are built and read in mdns.cpp, and sent in
// mdns_socket.cpp.
#include <ctype.h>
#include <string.h>

#include "c5lt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mdns.h"
#include "mdns_socket.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace netname {
namespace {

const char* kTag = "netname";
constexpr const char* kDefault = "001";
constexpr char kShared[] = "timer";

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
char name[kMaxName + 1] = "001";
uint32_t address;            // network order; 0 = none
volatile bool changed;       // announce (and join the group again)

void copyName(char* out) {
    portENTER_CRITICAL(&lock);
    memcpy(out, name, sizeof name);
    portEXIT_CRITICAL(&lock);
}

void task(void*) {
    // The network stack starts in eth::begin, after this task: a socket
    // before it panics. An address means the stack is up.
    while (!address) vTaskDelay(pdMS_TO_TICKS(200));
    int sock = mdns::openSocket(250);
    if (sock < 0) {
        // Not given up: a task that deletes itself keeps its stack while the timer scans.
        ESP_LOGE(kTag, "no socket on port %u, tried again every 10 s", mdns::kPort);
        while (sock < 0) vTaskDelay(pdMS_TO_TICKS(10000)), sock = mdns::openSocket(250);
        ESP_LOGW(kTag, "answering on port %u after all", mdns::kPort);
    }

    static uint8_t in[512];
    char n[kMaxName + 1];
    int announcesLeft = 0;
    TickType_t nextAnnounce = 0;
    mdns::Shared shared(kShared);
    for (;;) {
        uint32_t ip = address;
        if (changed && ip) {
            changed = false;
            if (!mdns::join(sock, ip)) ESP_LOGW(kTag, "cannot join the mDNS group");
            announcesLeft = 3;   // RFC 6762: at least two, a second apart
            nextAnnounce = xTaskGetTickCount();
        }
        copyName(n);
        if (announcesLeft && ip && (int32_t)(xTaskGetTickCount() - nextAnnounce) >= 0) {
            mdns::announce(sock, n, ip);
            --announcesLeft;
            nextAnnounce = xTaskGetTickCount() + pdMS_TO_TICKS(1000);
        }
        // Not when it is this timer's own name, which it answers to anyhow.
        shared.start(strcmp(n, kShared) ? ip : 0, pdTICKS_TO_MS(xTaskGetTickCount()));
        const mdns::Shared::Do now = shared.step(pdTICKS_TO_MS(xTaskGetTickCount()));
        if (now == mdns::Shared::Do::Ask) mdns::ask(sock, kShared);
        if (now == mdns::Shared::Do::Announce) mdns::announce(sock, kShared, ip);

        sockaddr_in from = {};
        socklen_t fromLen = sizeof from;
        int got = recvfrom(sock, in, sizeof in, 0, (sockaddr*)&from, &fromLen);
        if (got <= 0 || !ip) continue;
        mdns::reply(sock, in, (size_t)got, from, n, ip);
        shared.heard(in, (size_t)got, pdTICKS_TO_MS(xTaskGetTickCount()));
        if (shared.ours()) mdns::reply(sock, in, (size_t)got, from, kShared, ip);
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
    if (xTaskCreate(task, "mdns", 3072, nullptr, c5lt::kWebPriority, nullptr) != pdPASS)
        ESP_LOGE(kTag, "no memory for the name task: only found by its address");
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
