#include "goggle_radio.h"

#include <Arduino.h>
#include <string.h>

#include "esp_mac.h"
#include "esp_now.h"
#include "esp_wifi.h"

namespace goggleRadio {
namespace {

constexpr int kPriority = 1;         // as loop(): below the link's task
constexpr uint32_t kStack = 3584;
// The poll reaches the modem over a UART and goes out after that; its last
// part is kept free, as a packet nobody acknowledges is sent again.
constexpr uint32_t kIntoPollMs = 8, kBeforeEndMs = 25;
constexpr uint32_t kNoPollMs = 2600;   // longer than between two polls: no modem that could be disturbed
constexpr uint32_t kSentMs = 40;

Next next;
TaskHandle_t task;
SemaphoreHandle_t radioLock;   // held while sending and while the mode changes
SemaphoreHandle_t done;
volatile uint32_t pollAirMs;
volatile bool on, acknowledged;
volatile uint32_t sent, answered;
const char* volatile error;
uint8_t ownMac[6];

void onSent(const esp_now_send_info_t*, esp_now_send_status_t status) {
    acknowledged = status == ESP_NOW_SEND_SUCCESS;
    xSemaphoreGive(done);
}

const char* sendAs(const goggles::Uid& to, const uint8_t* data, size_t n) {
    if (esp_wifi_set_mac(WIFI_IF_STA, to.b) != ESP_OK) return "the address could not be set";
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, to.b, 6);
    peer.channel = 0;   // the interface's
    peer.ifidx = WIFI_IF_STA;
    if (esp_now_add_peer(&peer) != ESP_OK) return "no room for the receiver";
    xSemaphoreTake(done, 0);
    const char* why = nullptr;
    if (esp_now_send(to.b, data, n) != ESP_OK) why = "the packet was not taken";
    else if (!xSemaphoreTake(done, pdMS_TO_TICKS(kSentMs))) why = "the packet was not sent";
    esp_now_del_peer(to.b);
    return why;
}

// What there is for this poll, until endMs.
void send(uint32_t round, uint32_t endMs) {
    xSemaphoreTake(radioLock, portMAX_DELAY);
    bool any = false;
    while (on && (int32_t)(endMs - millis()) > 0) {
        goggles::Uid to;
        uint8_t data[goggles::kMaxFrame];
        size_t n;
        if (!next(round, &to, data, &n)) break;
        any = true;
        const char* why = sendAs(to, data, n);
        error = why;
        if (why) continue;
        sent = sent + 1;
        if (acknowledged) answered = answered + 1;
    }
    if (any && esp_wifi_set_mac(WIFI_IF_STA, ownMac) != ESP_OK) error = "the own address was not set back";
    xSemaphoreGive(radioLock);
}

void run(void*) {
    for (uint32_t round = 0;; ++round) {
        bool poll = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(kNoPollMs));
        uint32_t from = millis(), airMs = pollAirMs;
        if (poll) vTaskDelay(pdMS_TO_TICKS(kIntoPollMs));
        if (on) send(round, poll ? from + (airMs > kBeforeEndMs ? airMs - kBeforeEndMs : 0) : from + kNoPollMs);
    }
}

}  // namespace

void begin(Next n) {
    next = n;
    radioLock = xSemaphoreCreateMutex();
    done = xSemaphoreCreateBinary();
    esp_read_mac(ownMac, ESP_MAC_WIFI_STA);
    if (!radioLock || !done || xTaskCreatePinnedToCore(run, "goggles", kStack, nullptr, kPriority, &task, xPortGetCoreID()) != pdPASS)
        error = "no memory", task = nullptr;
}

void stop() {
    if (!task || !on) return;
    xSemaphoreTake(radioLock, portMAX_DELAY);
    on = false;
    esp_now_deinit();
    xSemaphoreGive(radioLock);
}

void start() {
    if (!task || on) return;
    xSemaphoreTake(radioLock, portMAX_DELAY);
    uint8_t channel;
    wifi_second_chan_t second;
    if (esp_wifi_set_channel(kChannel, WIFI_SECOND_CHAN_NONE) != ESP_OK || esp_wifi_get_channel(&channel, &second) != ESP_OK ||
        channel != kChannel)
        error = "the Wi-Fi channel could not be set";
    else if (esp_now_init() != ESP_OK || esp_now_register_send_cb(onSent) != ESP_OK)
        error = "ESP-NOW did not start";
    else {
        error = nullptr;
        on = true;
    }
    xSemaphoreGive(radioLock);
}

void polling(uint32_t airMs) {
    if (!on) return;
    pollAirMs = airMs;
    xTaskNotifyGive(task);
}

goggles::Radio state() { return {on, sent, answered, error}; }

}  // namespace goggleRadio
