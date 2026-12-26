#include "pair_esp.h"

#include "bootloader_random.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_rom_sys.h"
#include "nvs.h"
#include "rng.h"
#include "third_party/monocypher/monocypher.h"

namespace pairesp {
namespace {
const char* kTag = "pair";
const char* kSpace = "c5gate";
const char* kPair = "pair";
const char* kName = "owner";
const char* kOnlyOwn = "onlyown";
// Of firmware up to alpha.28.
const char* const kOld[] = {"lent", "lentname", "kept"};
const char* kErased = "erased";

// Its change and what else belongs to it, or an error in the log.
template <typename F>
bool change(const char* what, F f) {
    nvs_handle_t h;
    esp_err_t e = nvs_open(kSpace, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = f(h);
        if (e == ESP_OK) e = nvs_commit(h);
        nvs_close(h);
    }
    if (e != ESP_OK) ESP_LOGE(kTag, "%s: %s", what, esp_err_to_name(e));
    return e == ESP_OK;
}

esp_err_t without(nvs_handle_t h, const char* key) {
    const esp_err_t e = nvs_erase_key(h, key);
    return e == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : e;
}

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

Store::Loaded::~Loaded() { crypto_wipe(record, sizeof record); }

void Store::load(Loaded& out) {
    nvs_handle_t h;
    out.n = 0, out.name[0] = 0, out.onlyOwn = false;
    esp_err_t e = nvs_open(kSpace, NVS_READONLY, &h);
    if (e == ESP_ERR_NVS_NOT_FOUND) return;
    size_t size = sizeof out.record;
    bool old = false;
    if (e == ESP_OK) {
        for (const char* key : kOld) old |= nvs_find_key(h, key, nullptr) == ESP_OK;
        e = nvs_get_blob(h, kPair, out.record, &size);
        if (e != ESP_ERR_NVS_NOT_FOUND) {
            size_t length = sizeof out.name;
            if (nvs_get_str(h, kName, out.name, &length) != ESP_OK) out.name[0] = 0;
            uint8_t on = 0;
            const esp_err_t only = nvs_get_u8(h, kOnlyOwn, &on);
            out.onlyOwn = only == ESP_OK && on;
            if (only != ESP_OK && only != ESP_ERR_NVS_NOT_FOUND) ESP_LOGE(kTag, "whether others may use it: %s", esp_err_to_name(only));
        }
        nvs_close(h);
    }
    if (old)
        change("what older firmware stored of a loan is not forgotten", [](nvs_handle_t w) {
            esp_err_t e = ESP_OK;
            for (const char* key : kOld)
                if (e == ESP_OK) e = without(w, key);
            return e;
        });
    if (e == ESP_ERR_NVS_NOT_FOUND) return;
    out.n = e == ESP_OK && size ? size : 1;
    if (e != ESP_OK) ESP_LOGE(kTag, "the stored pair: %s", esp_err_to_name(e));
}

bool Store::save(const uint8_t* record, size_t n) {
    return change("the pair is not stored", [&](nvs_handle_t h) {
        esp_err_t e = without(h, kName);   // of the one before
        if (e == ESP_OK) e = without(h, kOnlyOwn);
        if (e == ESP_OK) e = nvs_set_blob(h, kPair, record, n);
        if (e == ESP_OK) nvs_erase_key(h, kErased);   // not there most of the time
        return e;
    });
}

bool Store::saveName(const char* name) {
    return change("the name is not stored", [&](nvs_handle_t h) { return nvs_set_str(h, kName, name); });
}

bool Store::move(const uint8_t* record, size_t n) {
    return change("the channel is not stored", [&](nvs_handle_t h) { return nvs_set_blob(h, kPair, record, n); });
}

bool Store::saveOnlyOwn(bool on) {
    return change("whether others may use it is not stored", [&](nvs_handle_t h) { return on ? nvs_set_u8(h, kOnlyOwn, 1) : without(h, kOnlyOwn); });
}

bool Store::erase() {
    return change("the pair is not forgotten", [&](nvs_handle_t h) {
        const esp_err_t e = without(h, kPair);
        if (e == ESP_OK) without(h, kName), without(h, kOnlyOwn);   // save() sees to it that none is left for the next
        return e;
    });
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
