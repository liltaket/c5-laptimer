#include "pair_esp.h"

#include "bootloader_random.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "nvs.h"
#include "rng.h"

namespace pairesp {
namespace {
const char* kTag = "pair";
const char* kSpace = "c5gate";
const char* kPair = "pair";
const char* kOwner = "owner";
const char* kErased = "erased";
}  // namespace

void seedRandom() {
    bootloader_random_enable();
    rng::gather(esp_fill_random, esp_rom_delay_us);
    bootloader_random_disable();
}

uint32_t timerId() {
    uint8_t mac[8] = {};
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_BASE));
    return mac[2] | mac[3] << 8 | (uint32_t)mac[4] << 16 | (uint32_t)mac[5] << 24;
}

bool poweredOn() { return esp_reset_reason() == ESP_RST_POWERON; }

size_t Store::load(uint8_t (&record)[pairing::kRecordBytes]) {
    nvs_handle_t h;
    esp_err_t e = nvs_open(kSpace, NVS_READONLY, &h);
    if (e == ESP_ERR_NVS_NOT_FOUND) return 0;
    size_t size = sizeof record;
    if (e == ESP_OK) {
        e = nvs_get_blob(h, kPair, record, &size);
        nvs_close(h);
        if (e == ESP_ERR_NVS_NOT_FOUND) return 0;
    }
    if (e == ESP_OK && size) return size;
    ESP_LOGE(kTag, "the stored pair: %s", esp_err_to_name(e));
    return 1;
}

void Store::loadOwner(char (&name)[pairing::kOwnerBytes + 1]) {
    nvs_handle_t h;
    name[0] = 0;
    if (nvs_open(kSpace, NVS_READONLY, &h) != ESP_OK) return;
    size_t size = sizeof name;
    if (nvs_get_str(h, kOwner, name, &size) != ESP_OK) name[0] = 0;
    nvs_close(h);
}

bool Store::saveOwner(const char* name) {
    nvs_handle_t h;
    esp_err_t e = nvs_open(kSpace, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_set_str(h, kOwner, name);
        if (e == ESP_OK) e = nvs_commit(h);
        nvs_close(h);
    }
    if (e != ESP_OK) ESP_LOGE(kTag, "the owner's name is not stored: %s", esp_err_to_name(e));
    return e == ESP_OK;
}

bool Store::save(const uint8_t* record, size_t n) {
    nvs_handle_t h;
    esp_err_t e = nvs_open(kSpace, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_erase_key(h, kOwner);   // of the pair before, if erasing it with that failed
        if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;
        if (e == ESP_OK) e = nvs_set_blob(h, kPair, record, n);
        if (e == ESP_OK) e = nvs_commit(h);
        if (e == ESP_OK) nvs_erase_key(h, kErased);   // not there most of the time
        nvs_close(h);
    }
    if (e != ESP_OK) ESP_LOGE(kTag, "the pair is not stored: %s", esp_err_to_name(e));
    return e == ESP_OK;
}

bool Store::erase() {
    nvs_handle_t h;
    esp_err_t e = nvs_open(kSpace, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_erase_key(h, kPair);
        if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;
        nvs_erase_key(h, kOwner);   // not there without a name
        if (e == ESP_OK) e = nvs_commit(h);
        nvs_close(h);
    }
    if (e != ESP_OK) ESP_LOGE(kTag, "the pair is not forgotten: %s", esp_err_to_name(e));
    return e == ESP_OK;
}

bool erased() {
    nvs_handle_t h;
    uint8_t on = 0;
    if (nvs_open(kSpace, NVS_READONLY, &h) != ESP_OK) return false;
    nvs_get_u8(h, kErased, &on);
    nvs_close(h);
    return on;
}

void noteErased() {
    nvs_handle_t h;
    if (nvs_open(kSpace, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_u8(h, kErased, 1) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

}  // namespace pairesp
