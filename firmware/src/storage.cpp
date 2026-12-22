#include "storage.h"

#include "esp_err.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "pair_esp.h"

namespace storage {

void begin() {
    static const char* kTag = "storage";
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGE(kTag, "settings unreadable (%s): erased, the defaults apply", esp_err_to_name(e));
        e = nvs_flash_erase();
        if (e == ESP_OK) e = nvs_flash_init();
        if (e == ESP_OK) pairesp::noteErased();   // the pair is gone too: the timer's page says so
    }
    if (e != ESP_OK) ESP_LOGE(kTag, "no settings storage (%s): the defaults apply and nothing is saved", esp_err_to_name(e));
}

}  // namespace storage
