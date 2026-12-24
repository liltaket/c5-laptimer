#include "ntp.h"

#include <string.h>
#include <unistd.h>

#include "c5lt.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif_ip_addr.h"
#include "esp_random.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gps.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "ntp_logic.h"
#include "race.h"

namespace ntp {
namespace {

const char* kTag = "ntp";
constexpr char kPublic[] = "time.cloudflare.com";   // under 32 bytes: CMakeLists.txt
constexpr uint32_t kStack = 4096;
constexpr size_t kFreeBytes = 16 * 1024;   // left for the web server while it asks, else it waits
constexpr int kAnswerMs = 2000;

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
Held held;           // under lock
Schedule schedule;   // the Ethernet task's
enum class Asked : uint8_t { No, Waiting, Answered, Silent };
volatile Asked asked = Asked::No;
TaskHandle_t asker;   // step() deletes it: one that deletes itself keeps its stack until the idle task runs, which it does not while the timer scans
bool told, silent, tight;   // logged: the first answer, the first question without one, and that memory is short

bool askServer(uint32_t ipv4, Answer* out, int64_t* gotUs) {
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) return false;
    timeval wait = {kAnswerMs / 1000, kAnswerMs % 1000 * 1000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(123);
    to.sin_addr.s_addr = ipv4;
    uint8_t packet[kPacketBytes];
    const uint64_t token = (uint64_t)esp_random() << 32 | esp_random();
    ask(token, packet);
    // Connected: only that server's packets come in.
    bool good = connect(s, (sockaddr*)&to, sizeof to) == 0;
    const int64_t sentUs = esp_timer_get_time();
    good = good && send(s, packet, sizeof packet, 0) == (int)sizeof packet;
    while (good) {
        int n = recv(s, packet, sizeof packet, 0);
        *gotUs = esp_timer_get_time();
        if (n > 0 && read(packet, (size_t)n, token, sentUs, *gotUs, out)) break;
        good = n > 0 && *gotUs - sentUs < kAnswerMs * 1000LL;   // another packet: the answer may follow
    }
    close(s);
    return good;
}

uint32_t publicServer() {
    addrinfo want = {}, *found = nullptr;
    want.ai_family = AF_INET;
    want.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(kPublic, nullptr, &want, &found) != 0 || !found) return 0;
    uint32_t ipv4 = ((sockaddr_in*)found->ai_addr)->sin_addr.s_addr;
    freeaddrinfo(found);
    return ipv4;
}

void task(void*) {
    Answer a;
    int64_t gotUs = 0;
    const ip_addr_t* named = esp_sntp_getserver(0);   // from the router's DHCP answer
    uint32_t server = named ? ip_addr_get_ip4_u32(named) : 0;
    bool good = server && askServer(server, &a, &gotUs);
    if (!good && (server = publicServer())) good = askServer(server, &a, &gotUs);
    if (good) {
        portENTER_CRITICAL(&lock);
        held.known = true;
        held.atUs = gotUs;
        held.utcUs = a.utcUs;
        held.errorMs = a.errorMs;
        portEXIT_CRITICAL(&lock);
        if (!told) ESP_LOGW(kTag, "the time from " IPSTR ", to %lu ms", IP2STR((esp_ip4_addr_t*)&server), (unsigned long)a.errorMs);
        told = true;
    } else if (!silent) {
        ESP_LOGW(kTag, "no time server answered: asked again now and then");
        silent = true;
    }
    asked = good ? Asked::Answered : Asked::Silent;
    vTaskSuspend(nullptr);
}

}  // namespace

void begin() { esp_sntp_servermode_dhcp(true); }

void step(int64_t nowUs, uint32_t address) {
    if (c5lt::safeMode()) return;
    if (asked == Asked::Answered || asked == Asked::Silent) {
        schedule.done(nowUs, asked == Asked::Answered);
        asked = Asked::No;
        if (asker) vTaskDelete(asker);
        asker = nullptr;
    }
    uint8_t state;
    uint32_t startMs;
    race::snapshot(&state, &startMs);
    int64_t utcUs;
    if (!schedule.step(nowUs, address, state != 0 || gps::toUtcUs(nowUs, &utcUs) || eth::updating())) return;
    const size_t free = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    if (free < kFreeBytes + kStack) {
        if (!tight) ESP_LOGW(kTag, "no time server asked: %u bytes of memory free", (unsigned)free);
        tight = true;
        schedule.done(nowUs, false);   // again in a while
        return;
    }
    asked = Asked::Waiting;
    if (xTaskCreate(task, "ntp", kStack, nullptr, c5lt::kWebPriority, &asker) != pdPASS) {
        asker = nullptr;
        asked = Asked::Silent;
    }
}

bool utc(int64_t nowUs, int64_t* utcMs, uint32_t* errorMs) {
    portENTER_CRITICAL(&lock);
    const Held h = held;
    portEXIT_CRITICAL(&lock);
    return h.utc(nowUs, utcMs, errorMs);
}

}  // namespace ntp
