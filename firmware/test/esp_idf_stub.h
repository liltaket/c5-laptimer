// What src/lora.cpp uses of ESP-IDF, for test_lora_task.cpp: run.sh makes
// every ESP-IDF header it includes this one. The test has the clock, the
// pins and the SPI bus; there is one task, so locks do nothing.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_LOGE(tag, ...) ((void)(tag), (void)snprintf(nullptr, 0, __VA_ARGS__))
#define ESP_LOGW ESP_LOGE
#define IRAM_ATTR
int64_t esp_timer_get_time();
uint32_t esp_random();
void esp_restart();
inline void esp_rom_delay_us(uint32_t) {}
inline void esp_rom_gpio_pad_select_gpio(int) {}

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
// Blocks, as on the C5: they need braces of their own after an if or an else.
#define portENTER_CRITICAL(m) {(void)(m);}
#define portEXIT_CRITICAL(m) {(void)(m);}
#define portYIELD_FROM_ISR(x) ((void)(x))
#define portMAX_DELAY 0xffffffffu
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
typedef void *SemaphoreHandle_t, *TaskHandle_t;
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;
inline SemaphoreHandle_t xSemaphoreCreateMutex() { static int m; return &m; }
inline bool taken = false;   // by a task that does not give it back
inline int xSemaphoreTake(SemaphoreHandle_t, TickType_t) { return taken ? pdFALSE : pdTRUE; }
inline int xSemaphoreGive(SemaphoreHandle_t) { return pdTRUE; }
inline void vTaskNotifyGiveFromISR(TaskHandle_t, BaseType_t*) {}
inline uint32_t ulTaskNotifyTake(int, TickType_t) { return 0; }
inline UBaseType_t uxTaskPriorityGet(TaskHandle_t) { return 1; }
inline void vTaskPrioritySet(TaskHandle_t, UBaseType_t) {}
#ifdef TEST_HAS_TASKS   // the test runs them itself (test_no_ethernet.cpp)
int xTaskCreate(void (*)(void*), const char*, int, void*, int, TaskHandle_t*);
#else
inline const char* noTask = nullptr;   // this one does not start
inline int xTaskCreate(void (*)(void*), const char* name, int, void*, int, TaskHandle_t* task) {
    static int handle;
    if (noTask && !strcmp(noTask, name)) return pdFALSE;
    if (task) *task = &handle;
    return pdPASS;
}
#endif
void vTaskDelay(TickType_t ms);
int esp_task_wdt_add(TaskHandle_t);
int esp_task_wdt_reset();

#define MALLOC_CAP_DMA 1
#define MALLOC_CAP_INTERNAL 2
inline void* heap_caps_aligned_alloc(size_t a, size_t n, int) { return aligned_alloc(a, (n + a - 1) / a * a); }

typedef int gpio_num_t;
typedef int gpio_mode_t;
#define GPIO_MODE_OUTPUT 1
#define GPIO_MODE_INPUT 2
#define GPIO_INTR_POSEDGE 1
#define GPIO_INTR_DISABLE 0
struct gpio_config_t { uint64_t pin_bit_mask; int mode, pull_up_en, pull_down_en, intr_type; };
inline uint64_t configuredPins = 0;
inline int gpio_config(const gpio_config_t* c) { return configuredPins |= c->pin_bit_mask, ESP_OK; }
int gpio_get_level(gpio_num_t pin);
int gpio_set_level(gpio_num_t pin, uint32_t level);
inline int gpio_isr_handler_add(gpio_num_t, void (*)(void*), void*) { return ESP_OK; }

typedef void* spi_device_handle_t;
struct spi_transaction_t { size_t length; const void* tx_buffer; void* rx_buffer; };
struct spi_device_interface_config_t { int mode, clock_speed_hz, spics_io_num, queue_size; };
#define SPI2_HOST 1
inline int spi_bus_add_device(int, const spi_device_interface_config_t*, spi_device_handle_t* h) {
    static int device;
    *h = &device;
    return ESP_OK;
}
int spi_device_transmit(spi_device_handle_t, spi_transaction_t* t);
typedef void* httpd_handle_t;
