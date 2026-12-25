// What src/scan_lend.cpp uses of ESP-IDF, for test_scan_lend.cpp: run.sh makes
// the headers it includes this one. The test has the processor.
#pragma once

#include "esp_idf_stub.h"

typedef struct esp_timer* esp_timer_handle_t;
struct esp_timer_create_args_t { void (*callback)(void*); void* arg; const char* name; };
esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* out);
esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us);
esp_err_t esp_timer_stop(esp_timer_handle_t t);
void esp_task_wdt_reset();
#define ESP_ERROR_CHECK(x) ((x) == ESP_OK ? (void)0 : abort())
inline TaskHandle_t xTaskGetCurrentTaskHandle() { return nullptr; }
void setPriority(UBaseType_t p);
UBaseType_t priority();
#define vTaskPrioritySet(task, p) setPriority(p)
#define uxTaskPriorityGet(task) priority()
