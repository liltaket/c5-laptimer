#include "periph.h"

#include "c5lt.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gps.h"
#include "lora.h"
#include "power.h"

namespace periph {
namespace {

constexpr int64_t kPowerEveryUs = 2 * 1000000;
// At least this often; a LoRa packet wakes the task at once (lora::poll).
constexpr TickType_t kTick = pdMS_TO_TICKS(100);   // GPS: 9600 baud is under 100 bytes per tick

void task(void*) {
    int64_t nextPower = 0;
    for (;;) {
        int64_t now = esp_timer_get_time();
        gps::poll(now);
        lora::poll(now);
        if (now >= nextPower) {
            nextPower = now + kPowerEveryUs;
            power::poll();
        }
        ulTaskNotifyTake(pdTRUE, kTick);
    }
}

}  // namespace

void start() {
    if (xTaskCreate(task, "periph", 4096, nullptr, c5lt::kTaskPriority, nullptr) != pdPASS)
        ESP_LOGE("periph", "no memory for the peripheral task: battery guard NOT running");
}

}  // namespace periph
