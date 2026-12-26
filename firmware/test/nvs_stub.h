// What src/pair_esp.cpp and the base station's pair_store.cpp use of ESP-IDF,
// for test_pair_store.cpp, which has the storage and the source of noise.
// run.sh makes every ESP-IDF header they include this one.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NVS_NOT_FOUND 0x1102
#define ESP_ERR_NVS_INVALID_LENGTH 0x110c
#define ESP_LOGE(tag, ...) ((void)(tag), (void)snprintf(nullptr, 0, __VA_ARGS__))
#define ESP_ERROR_CHECK(x) ((x) == ESP_OK ? (void)0 : abort())
inline const char* esp_err_to_name(esp_err_t) { return "failed"; }

typedef uint32_t nvs_handle_t;
enum nvs_open_mode_t { NVS_READONLY, NVS_READWRITE };
enum nvs_type_t { NVS_TYPE_ANY };
esp_err_t nvs_open(const char* name, nvs_open_mode_t mode, nvs_handle_t* h);
void nvs_close(nvs_handle_t h);
esp_err_t nvs_commit(nvs_handle_t h);
esp_err_t nvs_set_blob(nvs_handle_t h, const char* key, const void* d, size_t n);
esp_err_t nvs_get_blob(nvs_handle_t h, const char* key, void* out, size_t* n);
esp_err_t nvs_set_str(nvs_handle_t h, const char* key, const char* s);
esp_err_t nvs_get_str(nvs_handle_t h, const char* key, char* out, size_t* n);
esp_err_t nvs_set_u8(nvs_handle_t h, const char* key, uint8_t v);
esp_err_t nvs_get_u8(nvs_handle_t h, const char* key, uint8_t* out);
esp_err_t nvs_erase_key(nvs_handle_t h, const char* key);
esp_err_t nvs_find_key(nvs_handle_t, const char* key, nvs_type_t* type);   // type: not asked for by anybody

void bootloader_random_enable();
void bootloader_random_disable();
void esp_fill_random(void* out, size_t n);
void esp_rom_delay_us(uint32_t us);

enum { ESP_MAC_BASE };
inline esp_err_t esp_read_mac(uint8_t* mac, int) { return memset(mac, 2, 6), ESP_OK; }
