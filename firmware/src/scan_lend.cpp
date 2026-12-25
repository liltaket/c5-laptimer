#include "scan_lend.h"

#include "c5lt.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace lend {
namespace {

TaskHandle_t scanTask;
esp_timer_handle_t timer;

void end(void*) {
    // Before the scan has stepped aside, held up by a task above it: once more,
    // or nothing would put it back.
    if (uxTaskPriorityGet(scanTask) == c5lt::kScanPriority) ESP_ERROR_CHECK(esp_timer_start_once(timer, c5lt::kLendUs));
    else vTaskPrioritySet(scanTask, c5lt::kScanPriority);
}

}  // namespace

void begin() {
    scanTask = xTaskGetCurrentTaskHandle();
    esp_timer_create_args_t a = {};
    a.callback = end;
    a.name = "scan_lend";
    ESP_ERROR_CHECK(esp_timer_create(&a, &timer));
}

void ifDue(int64_t& sliceStartUs) {
    if (esp_timer_get_time() - sliceStartUs < c5lt::kScanSliceUs) return;
    ESP_ERROR_CHECK(esp_timer_start_once(timer, c5lt::kLendUs));
    vTaskPrioritySet(nullptr, c5lt::kLendPriority);   // the ready tasks above it run now
    // Back here once none of them is ready, or end() has run.
    esp_timer_stop(timer);   // fails harmlessly if it has fired
    vTaskPrioritySet(nullptr, c5lt::kScanPriority);
    esp_task_wdt_reset();   // the loop is alive and the tasks below it have had their turn
    sliceStartUs = esp_timer_get_time();
}

}  // namespace lend
