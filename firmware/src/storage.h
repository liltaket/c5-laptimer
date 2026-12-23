// The settings storage (NVS): every module keeps its settings there.
#pragma once

#include <stddef.h>

#include "nvs.h"

namespace storage {
// Once at boot, after the log and before the first module reads its settings.
// Storage that cannot be read any more (full of old pages, or written by a
// newer ESP-IDF) is erased. That, and a failure, go into the log: the
// settings are then the defaults.
void begin();

// What is stored under a key in a module's space: ESP_OK if it is all of
// size, ESP_ERR_NVS_NOT_FOUND if nothing was ever saved there.
inline esp_err_t load(const char* space, const char* key, void* out, size_t size) {
    nvs_handle_t h;
    esp_err_t e = nvs_open(space, NVS_READONLY, &h);
    if (e != ESP_OK) return e;
    size_t got = size;
    e = nvs_get_blob(h, key, out, &got);
    nvs_close(h);
    return e == ESP_OK && got != size ? ESP_ERR_NVS_INVALID_LENGTH : e;
}

// What is there already is not written again.
inline bool save(const char* space, const char* key, const void* data, size_t size) {
    nvs_handle_t h;
    if (nvs_open(space, NVS_READWRITE, &h) != ESP_OK) return false;
    const bool ok = nvs_set_blob(h, key, data, size) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}
}  // namespace storage
