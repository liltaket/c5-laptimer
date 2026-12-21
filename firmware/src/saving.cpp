#include "saving.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "saving_logic.h"

namespace saving {
namespace {

const char* kTag = "saving";
constexpr uint8_t kStoredVersion = 1;
struct Stored {
    uint8_t version;
    hw::SavingSettings settings;
};

portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
hw::SavingSettings current;   // in force; saved by poll() when unsaved
bool unsaved = false;

}  // namespace

void begin() {
    nvs_handle_t h;
    if (nvs_flash_init() != ESP_OK || nvs_open("c5ui", NVS_READONLY, &h) != ESP_OK) return;
    Stored stored;
    size_t size = sizeof stored;
    esp_err_t e = nvs_get_blob(h, "saving", &stored, &size);
    nvs_close(h);
    if (e == ESP_ERR_NVS_NOT_FOUND) return;
    if (e != ESP_OK || size != sizeof stored || stored.version != kStoredVersion || !valid(stored.settings)) {
        ESP_LOGE(kTag, "stored settings unreadable: the defaults apply");
        return;
    }
    portENTER_CRITICAL(&lock);
    current = stored.settings;
    portEXIT_CRITICAL(&lock);
}

hw::SavingSettings get() {
    portENTER_CRITICAL(&lock);
    hw::SavingSettings s = current;
    portEXIT_CRITICAL(&lock);
    return s;
}

bool set(const hw::SavingSettings& s) {
    if (!valid(s)) return false;
    portENTER_CRITICAL(&lock);
    current = s;
    unsaved = true;
    portEXIT_CRITICAL(&lock);
    ESP_LOGW(kTag, "rest %s after %u min, %u looks/s; Ethernet off with no cable %s; GPS asleep at rest %s",
             s.rest ? "on" : "off", s.restMin, s.looksPerS, s.ethOff ? "on" : "off", s.gpsSleep ? "on" : "off");
    return true;
}

void poll() {
    portENTER_CRITICAL(&lock);
    const bool toSave = unsaved;
    const hw::SavingSettings s = current;
    portEXIT_CRITICAL(&lock);
    if (!toSave) return;
    nvs_handle_t h;
    bool ok = nvs_open("c5ui", NVS_READWRITE, &h) == ESP_OK;
    if (ok) {
        Stored stored = {kStoredVersion, s};
        ok = nvs_set_blob(h, "saving", &stored, sizeof stored) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
    }
    static bool failed = false;
    if (!ok && !failed) ESP_LOGE(kTag, "settings in force, but not saved (tried again every poll)");
    else if (ok && failed) ESP_LOGW(kTag, "settings saved");
    failed = !ok;
    if (!ok) return;
    portENTER_CRITICAL(&lock);
    if (current.rest == s.rest && current.restMin == s.restMin && current.looksPerS == s.looksPerS &&
        current.ethOff == s.ethOff && current.gpsSleep == s.gpsSleep)
        unsaved = false;   // not changed meanwhile
    portEXIT_CRITICAL(&lock);
}

}  // namespace saving
