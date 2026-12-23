#include "pair_store.h"

#include "nvs.h"

namespace {
constexpr char kSpace[] = "gate", kOwner[] = "owner";   // the station's Preferences are there too
const char* keyOf(base::Pairs::Slot slot) { return slot == base::Pairs::Slot::Pair ? "pair" : "pairing"; }

// What write does, stored. An erased key that was not there is erased.
template <typename Write>
bool stored(Write write) {
    nvs_handle_t h;
    if (nvs_open(kSpace, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e = write(h);
    if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    return e == ESP_OK;
}
}  // namespace

size_t PairStore::load(base::Pairs::Slot slot, uint8_t (&record)[pairing::kRecordBytes]) {
    nvs_handle_t h;
    size_t size = sizeof record;
    esp_err_t e = nvs_open(kSpace, NVS_READONLY, &h);
    if (e == ESP_OK) {
        e = nvs_get_blob(h, keyOf(slot), record, &size);
        nvs_close(h);
    }
    if (e == ESP_ERR_NVS_NOT_FOUND) return 0;
    return e == ESP_OK && size ? size : 1;
}

void PairStore::loadOwner(char (&name)[pairing::kOwnerBytes + 1]) {
    nvs_handle_t h;
    size_t size = sizeof name;
    if (nvs_open(kSpace, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_str(h, kOwner, name, &size) != ESP_OK) size = 0;
        nvs_close(h);
    } else {
        size = 0;
    }
    if (!size) name[0] = 0;
}

bool PairStore::save(base::Pairs::Slot slot, const uint8_t* record, size_t n) {
    return stored([&](nvs_handle_t h) { return n ? nvs_set_blob(h, keyOf(slot), record, n) : nvs_erase_key(h, keyOf(slot)); });
}

bool PairStore::saveOwner(const char* name) {
    return stored([&](nvs_handle_t h) { return *name ? nvs_set_str(h, kOwner, name) : nvs_erase_key(h, kOwner); });
}
