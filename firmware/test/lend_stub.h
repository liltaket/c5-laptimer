// What src/lend.cpp uses of ESP-IDF, for test_lend.cpp: run.sh makes each of
// its headers this one. The test is the scheduler.
#pragma once

#include <stdint.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERROR_CHECK(x) checked(x)
void checked(esp_err_t e);
#define ESP_TASK_TIMER_PRIO 22   // esp_task.h: configMAX_PRIORITIES - 3
typedef void* TaskHandle_t;
typedef unsigned UBaseType_t;
TaskHandle_t xTaskGetCurrentTaskHandle();
void vTaskPrioritySet(TaskHandle_t task, UBaseType_t priority);
typedef void* esp_timer_handle_t;
struct esp_timer_create_args_t {
    void (*callback)(void*);
    void* arg;
    const char* name;
};
esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* out);
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t us);
esp_err_t esp_timer_stop(esp_timer_handle_t timer);
int64_t esp_timer_get_time();
typedef void* httpd_handle_t;
