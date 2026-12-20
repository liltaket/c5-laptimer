#include "race.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "gate_link.h"
#include "leds.h"

namespace race {
namespace {

const char* kTag = "race";
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
uint8_t state = gate::kRaceStopped;
uint32_t startMs;
esp_timer_handle_t startTimer;

void onStart(void*) {
    portENTER_CRITICAL(&lock);
    state = gate::kRaceRunning;
    portEXIT_CRITICAL(&lock);
    leds::raceState(1);
}

}  // namespace

bool begin() {
    esp_timer_create_args_t a = {};
    a.callback = onStart;
    a.name = "race start";
    if (esp_timer_create(&a, &startTimer) == ESP_OK) return true;
    ESP_LOGE(kTag, "no race start timer: races cannot start");
    startTimer = nullptr;
    return false;
}

bool start(uint16_t delayMs) {
    if (!startTimer) return false;
    esp_timer_stop(startTimer);   // fails harmlessly if it is not running
    portENTER_CRITICAL(&lock);
    startMs = (uint32_t)(esp_timer_get_time() / 1000) + delayMs;
    state = gate::kRaceStaging;
    portEXIT_CRITICAL(&lock);
    if (!delayMs) onStart(nullptr);
    else if (esp_timer_start_once(startTimer, delayMs * 1000ULL) != ESP_OK) {
        stop();
        ESP_LOGE(kTag, "race start not timed");
        return false;
    }
    ESP_LOGW(kTag, "race starts in %u ms", delayMs);
    return true;
}

void stop() {
    if (startTimer) esp_timer_stop(startTimer);
    portENTER_CRITICAL(&lock);
    state = gate::kRaceStopped;
    portEXIT_CRITICAL(&lock);
    leds::raceState(0);
    ESP_LOGW(kTag, "race stopped");
}

void snapshot(uint8_t* s, uint32_t* ms) {
    portENTER_CRITICAL(&lock);
    *s = state;
    *ms = startMs;
    portEXIT_CRITICAL(&lock);
}

}  // namespace race
