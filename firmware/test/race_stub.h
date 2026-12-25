// What src/race.cpp uses of ESP-IDF, for test_race_tasks.cpp: run.sh makes the
// headers it includes this one. The test has the clock and the start timer, and
// can let another task run each time a lock is given back.
#pragma once

#include "nvs_stub.h"

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
void taskSwitch();
#define portENTER_CRITICAL(m) {(void)(m);}
#define portEXIT_CRITICAL(m) {(void)(m); taskSwitch();}

#undef ESP_LOGW
#define ESP_LOGW ESP_LOGI
#ifndef ESP_LOGI
#define ESP_LOGI(tag, ...) ((void)(tag), (void)snprintf(nullptr, 0, __VA_ARGS__))
#endif
uint32_t esp_random();
int64_t esp_timer_get_time();
typedef struct esp_timer* esp_timer_handle_t;
struct esp_timer_create_args_t { void (*callback)(void*); void* arg; const char* name; };
esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* out);
esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us);
esp_err_t esp_timer_stop(esp_timer_handle_t t);
