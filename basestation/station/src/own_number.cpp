#include "own_number.h"

#include "nvs.h"

namespace ownNumber {
namespace {
constexpr char kSpace[] = "gate", kKey[] = "number";   // main.cpp's settings
uint8_t number = 1;
nr::Names own;
}  // namespace

void begin() {
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open(kSpace, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, kKey, &v) != ESP_OK) v = 0;
        nvs_close(h);
    }
    number = nr::numberFrom(v);
    own = nr::names(number);
}

uint8_t get() { return number; }
const nr::Names& names() { return own; }

bool keep(uint8_t n) {
    nvs_handle_t h;
    if (nvs_open(kSpace, NVS_READWRITE, &h) != ESP_OK) return false;
    const bool ok = nvs_set_u8(h, kKey, n) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

}  // namespace ownNumber
