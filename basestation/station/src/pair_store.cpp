#include "pair_store.h"

#include <stdio.h>

#include "nvs.h"

namespace {
constexpr char kSpace[] = "gate", kOwner[] = "owner", kUse[] = "pairuse", kOnlyOwn[] = "onlyown";   // the station's Preferences are there too

struct Key {
    char text[8];
    explicit Key(unsigned place) {
        if (place == base::Pairs::kPending) snprintf(text, sizeof text, "pairing");
        else snprintf(text, sizeof text, "pair%u", place % base::Pairs::kTimers);
    }
};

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

template <typename Read>
esp_err_t loaded(Read read) {
    nvs_handle_t h;
    esp_err_t e = nvs_open(kSpace, NVS_READONLY, &h);
    if (e != ESP_OK) return e;
    e = read(h);
    nvs_close(h);
    return e;
}
}  // namespace

size_t PairStore::load(unsigned place, uint8_t (&out)[base::Pairs::kStored]) {
    size_t size = sizeof out;
    const esp_err_t e = loaded([&](nvs_handle_t h) { return nvs_get_blob(h, Key(place).text, out, &size); });
    if (e == ESP_ERR_NVS_NOT_FOUND) return 0;
    return e == ESP_OK && size ? size : 1;
}

bool PairStore::save(unsigned place, const uint8_t* in, size_t n) {
    const Key key(place);
    return stored([&](nvs_handle_t h) { return n ? nvs_set_blob(h, key.text, in, n) : nvs_erase_key(h, key.text); });
}

uint8_t PairStore::loadUse() {
    uint8_t place;
    return loaded([&](nvs_handle_t h) { return nvs_get_u8(h, kUse, &place); }) == ESP_OK ? place : base::Pairs::kTimers;
}

bool PairStore::saveUse(uint8_t place) {
    return stored([&](nvs_handle_t h) { return nvs_set_u8(h, kUse, place); });
}

void PairStore::loadOwner(char (&name)[pairing::kOwnerBytes + 1]) {
    size_t size = sizeof name;
    if (loaded([&](nvs_handle_t h) { return nvs_get_str(h, kOwner, name, &size); }) != ESP_OK) name[0] = 0;
}

bool PairStore::saveOwner(const char* name) {
    return stored([&](nvs_handle_t h) { return *name ? nvs_set_str(h, kOwner, name) : nvs_erase_key(h, kOwner); });
}

bool PairStore::loadOnlyOwn() {
    uint8_t on;
    return loaded([&](nvs_handle_t h) { return nvs_get_u8(h, kOnlyOwn, &on); }) == ESP_OK && on;
}

bool PairStore::saveOnlyOwn(bool on) {
    return stored([&](nvs_handle_t h) { return on ? nvs_set_u8(h, kOnlyOwn, 1) : nvs_erase_key(h, kOnlyOwn); });
}
