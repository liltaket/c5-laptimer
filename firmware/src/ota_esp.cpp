#include "ota_esp.h"

#include <atomic>
#include <stdio.h>
#include <string.h>

#include "c5lt.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "power.h"
#include "timing.h"

namespace otaesp {
namespace {

const char* kTag = "update";
const char* kNvsSpace = "c5ota";
const char* kNvsKey = "manifest";

std::atomic<bool> confirmed{false};
std::atomic<int> restartAsked{0};   // 0 none, 1 normal, 2 update mode

class EspPlatform : public ota::Platform {
public:
    unsigned (*waiting)() = nullptr;

    void running(uint8_t (&id)[ota::kIdBytes], char (&version)[ota::kInfoVersion + 1], bool* onTrial) override {
        const esp_app_desc_t* d = esp_app_get_description();
        memcpy(id, d->app_elf_sha256, ota::kIdBytes);
        snprintf(version, sizeof version, "%s", d->version);
        esp_ota_img_states_t state;
        *onTrial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
                   state == ESP_OTA_IMG_PENDING_VERIFY;
    }
    bool readRunning(uint32_t offset, uint8_t* out, size_t n) override {
        const esp_partition_t* p = esp_ota_get_running_partition();
        return p && offset + n <= p->size && esp_partition_read(p, offset, out, n) == ESP_OK;
    }
    uint32_t slotSize() override {
        const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr);
        return p ? p->size : 0;
    }
    bool slotBegin(uint32_t imageSize) override {
        slot_ = esp_ota_get_next_update_partition(nullptr);
        if (!slot_) return false;
        ESP_LOGW(kTag, "erasing %s for %lu bytes", slot_->label, (unsigned long)imageSize);
        // Erases the image's size up front, so the writes that follow are quick.
        esp_err_t e = esp_ota_begin(slot_, imageSize, &handle_);
        if (e != ESP_OK) ESP_LOGE(kTag, "esp_ota_begin: %s", esp_err_to_name(e));
        open_ = e == ESP_OK;
        return open_;
    }
    bool slotWrite(const uint8_t* p, size_t n) override {
        if (!open_) return false;
        esp_err_t e = esp_ota_write(handle_, p, n);
        if (e != ESP_OK) ESP_LOGE(kTag, "esp_ota_write: %s", esp_err_to_name(e));
        return e == ESP_OK;
    }
    bool slotFinish() override {
        if (!open_) return false;
        open_ = false;
        esp_err_t e = esp_ota_end(handle_);
        if (e != ESP_OK) ESP_LOGE(kTag, "esp_ota_end: %s", esp_err_to_name(e));
        finished_ = e == ESP_OK;
        return finished_;
    }
    void slotAbort() override {
        if (open_) esp_ota_abort(handle_);
        open_ = finished_ = false;
    }
    bool slotActivate() override {
        if (!finished_ || !slot_) return false;
        esp_err_t e = esp_ota_set_boot_partition(slot_);
        if (e != ESP_OK) ESP_LOGE(kTag, "esp_ota_set_boot_partition: %s", esp_err_to_name(e));
        return e == ESP_OK;
    }
    bool keepManifest(const uint8_t* raw) override {
        nvs_handle_t h;
        if (nvs_flash_init() != ESP_OK || nvs_open(kNvsSpace, NVS_READWRITE, &h) != ESP_OK) return false;
        bool ok = nvs_set_blob(h, kNvsKey, raw, ota::kManifestBytes) == ESP_OK && nvs_commit(h) == ESP_OK;
        nvs_close(h);
        return ok;
    }
    void restart(bool updateMode) override { restartAsked.store(updateMode ? 2 : 1); }
    void confirm() override { confirmed.store(true); }
    ota::Error mayUpdate() override {
        // A race staged or running, ours or a LapRF client's, or passes
        // the base station has not taken yet.
        if (timing::raceRunning() || (waiting && waiting())) return ota::Error::Racing;
        hw::Power p;
        power::snapshot(p);
        return ota::batteryAllows(p) ? ota::Error::None : ota::Error::Battery;
    }

private:
    const esp_partition_t* slot_ = nullptr;
    esp_ota_handle_t handle_ = 0;
    bool open_ = false, finished_ = false;
};

EspPlatform espPlatform;

}  // namespace

bool takeManifest(uint8_t (&raw)[ota::kManifestBytes]) {
    nvs_handle_t h;
    if (nvs_flash_init() != ESP_OK || nvs_open(kNvsSpace, NVS_READWRITE, &h) != ESP_OK) return false;
    size_t size = sizeof raw;
    esp_err_t e = nvs_get_blob(h, kNvsKey, raw, &size);
    bool got = e == ESP_OK && size == sizeof raw;
    if (e != ESP_ERR_NVS_NOT_FOUND) {   // found, or there but not readable as one: gone either way
        nvs_erase_key(h, kNvsKey);
        nvs_commit(h);
    }
    nvs_close(h);
    return got;
}

ota::Platform& platform(unsigned (*waiting)()) {
    espPlatform.waiting = waiting;
    return espPlatform;
}

bool linkConfirmed() { return confirmed.load(); }

void restartIfAsked() {
    int asked = restartAsked.load();
    if (!asked) return;
    ESP_LOGW(kTag, "restarting %s", asked == 2 ? "into update mode" : "normally");
    c5lt::markGood();   // a restart on purpose: the next start is not safe mode
    esp_restart();
}

}  // namespace otaesp
