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
hw::SavingSettings current;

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
    portEXIT_CRITICAL(&lock);
    nvs_handle_t h;
    bool ok = nvs_open("c5ui", NVS_READWRITE, &h) == ESP_OK;
    if (ok) {
        Stored stored = {kStoredVersion, s};
        ok = nvs_set_blob(h, "saving", &stored, sizeof stored) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
    }
    ESP_LOGW(kTag, "rest %s after %u min, %u looks/s; Ethernet off with no cable %s; GPS asleep at rest %s%s",
             s.rest ? "on" : "off", s.restMin, s.looksPerS, s.ethOff ? "on" : "off", s.gpsSleep ? "on" : "off",
             ok ? "" : " (in force, but not saved: back to the old ones at the next start)");
    return true;
}

}  // namespace saving
