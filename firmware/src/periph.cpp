#include "periph.h"

#include "c5lt.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gps.h"
#include "lap_log.h"
#include "mode_log.h"
#include "power.h"
#include "race.h"
#include "saving.h"

namespace periph {
namespace {

constexpr int64_t kPowerEveryUs = 2 * 1000000;
constexpr TickType_t kTick = pdMS_TO_TICKS(100);   // GPS: under 400 bytes per tick at 38400 baud

void task(void*) {
    int64_t nextPower = 0;
    for (;;) {
        int64_t now = esp_timer_get_time();
        gps::poll(now, saving::parts().gps);
        race::poll();
        laplog::poll();
        if (now >= nextPower) {
            nextPower = now + kPowerEveryUs;
            power::poll();
            saving::poll();
        }
        modelog::poll();
        vTaskDelay(kTick);
    }
}

}  // namespace

void start() {
    if (xTaskCreate(task, "periph", 3072, nullptr, c5lt::kTaskPriority, nullptr) != pdPASS)
        ESP_LOGE("periph", "no memory for the peripheral task: battery guard NOT running");
}

}  // namespace periph
