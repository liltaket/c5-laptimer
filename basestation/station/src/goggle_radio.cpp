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
// At most 17 dBm from the chip: with the antenna's gain it stays under the
// 100 mW e.i.r.p. the band allows data transmission (firmware/src/lora_air.h).
// By itself the radio goes to 20 dBm. In quarter dBm; it takes the step below, 16.5.
constexpr int8_t kMaxPower = 17 * 4;

Next next;
TaskHandle_t task;
SemaphoreHandle_t radioLock;   // held while sending and while it is turned on or off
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

// Why not, or null.
const char* start() {
    // Fewer buffers than the libraries' own choice, as it only sends now and
    // then; nothing of it in flash.
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.static_rx_buf_num = 4;
    cfg.static_tx_buf_num = 0;
    cfg.dynamic_tx_buf_num = 32;
    cfg.tx_buf_type = 1;
    cfg.cache_tx_buf_num = 4;
    if (esp_wifi_init(&cfg) != ESP_OK || esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK || esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
        esp_wifi_start() != ESP_OK)
        return "the Wi-Fi radio did not start";
    uint8_t channel;
    wifi_second_chan_t second;
    if (esp_wifi_set_channel(kChannel, WIFI_SECOND_CHAN_NONE) != ESP_OK || esp_wifi_get_channel(&channel, &second) != ESP_OK ||
        channel != kChannel)
        return "the Wi-Fi channel could not be set";
    int8_t power;
    if (esp_wifi_set_max_tx_power(kMaxPower) != ESP_OK || esp_wifi_get_max_tx_power(&power) != ESP_OK || power > kMaxPower)
        return "the Wi-Fi power could not be limited";
    if (esp_now_init() != ESP_OK || esp_now_register_send_cb(onSent) != ESP_OK) return "ESP-NOW did not start";
    return nullptr;
}

// Also what start() left half done: each does nothing if there is nothing.
void stop() {
    esp_now_deinit();
    esp_wifi_stop();
    esp_wifi_deinit();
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

void turn(bool wanted) {
    static bool was = false;
    if (!task || wanted == was) return;
    was = wanted;
    xSemaphoreTake(radioLock, portMAX_DELAY);
    error = wanted ? start() : nullptr;
    on = wanted && !error;
    if (!on) stop();
    xSemaphoreGive(radioLock);
}

void polling(uint32_t airMs) {
    if (!on) return;
    pollAirMs = airMs;
    xTaskNotifyGive(task);
}

goggles::Radio state() { return {on, sent, answered, error}; }

}  // namespace goggleRadio
