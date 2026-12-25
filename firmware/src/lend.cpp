#include "lend.h"

#include "c5lt.h"
#include "esp_err.h"
#include "esp_task.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace lend {
namespace {

TaskHandle_t scan;
esp_timer_handle_t timer;

void end(void*) { vTaskPrioritySet(scan, c5lt::kScanPriority); }

}  // namespace

void begin() {
    scan = xTaskGetCurrentTaskHandle();
    esp_timer_create_args_t args = {};
    args.callback = end;
    args.name = "scan_lend";
    ESP_ERROR_CHECK(esp_timer_create(&args, &timer));
}

void now() {
    // Above the timer's own task until it steps aside: a task above the scan
    // that ran in between for kLendUs would let the timer end what had not
    // begun, and then nothing did.
    vTaskPrioritySet(nullptr, ESP_TASK_TIMER_PRIO + 1);
    ESP_ERROR_CHECK(esp_timer_start_once(timer, c5lt::kLendUs));
    vTaskPrioritySet(nullptr, c5lt::kLendPriority);   // the ready tasks above it run now
    // Back here once none of them is ready, or end() has run.
    esp_timer_stop(timer);   // fails harmlessly if it has fired
    vTaskPrioritySet(nullptr, c5lt::kScanPriority);
}

}  // namespace lend
