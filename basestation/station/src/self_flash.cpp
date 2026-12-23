#include "self_flash.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include "erase_partition.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_flash_partitions.h"
#include "esp_ota_ops.h"
#include "../../../firmware/src/gate_link.h"
#include "sdkconfig.h"
#include "self_update.h"

// Arduino keeps a new image itself unless told it is verified later: here,
// by loop().
extern "C" bool verifyRollbackLater() { return true; }

namespace selfFlash {
namespace {

constexpr uint32_t kKeepMs = 30000;      // a new image that runs this long, and reaches the modem, is kept
constexpr uint32_t kRestartMs = 1000;    // after a good upload: time for the answer to go out

// Writes the image into the other app slot, from its first byte on.
class Slot : public ota::Sink {
public:
    const esp_partition_t* part = nullptr;
    esp_ota_handle_t handle = 0;
    bool open = false;
    uint32_t written = 0;
    EraseAhead ahead;
    bool write(const uint8_t* p, size_t n) override {
        if (!open) {
            part = esp_ota_get_next_update_partition(nullptr);
            // It erases the first block itself, and leaves the rest to us.
            if (!part || esp_ota_begin(part, EraseAhead::kBlock, &handle) != ESP_OK) return false;
            open = true;
            written = 0;
            ahead.begin(part->address, EraseAhead::kBlock, part->size);
        }
        written += (uint32_t)n;
        return eraseTo(part, ahead, written) && esp_ota_write(handle, p, n) == ESP_OK;
    }
    void abort() {
        if (open) esp_ota_abort(handle);
        open = false;
    }
};

selfUpdate::Reader reader(ota::kPublicKey, CONFIG_IDF_FIRMWARE_CHIP_ID);
Slot slot;
const char* error = nullptr;
bool uploading = false;
uint32_t restartAt = 0;
bool restartDue = false, kept = false, onTrial = false;
RTC_NOINIT_ATTR uint32_t triedAgain;   // the image that had its trial twice, kept over restarts

uint32_t thisImage() {
    uint32_t id;
    memcpy(&id, esp_app_get_description()->app_elf_sha256, sizeof id);
    return id;
}

}  // namespace

void begin() {
    esp_ota_img_states_t state;
    onTrial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
              state == ESP_OTA_IMG_PENDING_VERIFY;
    const esp_app_desc_t* d = esp_app_get_description();
    Serial.printf("# base station firmware %s%s\n", d->version, onTrial ? ", on trial" : "");
}

void loop(uint32_t nowMs, bool modemReady) {
    if (onTrial && !kept && nowMs >= kKeepMs && modemReady) {
        kept = true;
        onTrial = esp_ota_mark_app_valid_cancel_rollback() != ESP_OK;
        Serial.printf("# base station firmware %s\n", onTrial ? "could not be kept" : "kept");
    }
    if (restartDue && (int32_t)(nowMs - restartAt) >= 0) {
        Serial.printf("# restarting into the new firmware\n");
        Serial.flush();
        esp_restart();
    }
}

void uploadStart() {
    slot.abort();
    const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
    reader.begin(&slot, next ? next->size : 0);
    error = nullptr;
    uploading = true;
    Serial.printf("# base station firmware: receiving\n");
}

void uploadWrite(const uint8_t* p, size_t n) {
    if (uploading && !error && !reader.feed(p, n)) error = reader.why();
}

bool uploadEnd() {
    if (!uploading) return false;
    uploading = false;
    if (!error && !reader.finish()) error = reader.why();
    if (!error) {
        slot.open = false;
        // Checks the image as the bootloader will.
        if (esp_ota_end(slot.handle) != ESP_OK) error = "the image does not check out on this board";
    }
    if (error) {
        slot.abort();
        Serial.printf("# base station firmware refused: %s\n", error);
        return false;
    }
    Serial.printf("# base station firmware %s written, longest flash erase %lu ms\n", reader.manifest().version,
                  (unsigned long)slot.ahead.longestMs());
    return true;
}

void uploadAborted(const char* why) {
    if (!uploading) return;
    uploading = false;
    slot.abort();
    drop(why);
}

void start(uint32_t nowMs) {
    if (esp_ota_set_boot_partition(slot.part) != ESP_OK) return drop("the base station could not switch to it");
    triedAgain = 0;
    restartDue = true;
    restartAt = nowMs + kRestartMs;
}

void drop(const char* why) {
    error = why;
    Serial.printf("# base station firmware dropped: %s\n", why);
}

const char* uploadError() { return error; }

bool restarting() { return restartDue; }

bool mayGoBack() { return onTrial; }

// The bootloader goes back from an image it finds "pending verify" and gives
// a "new" one a trial. Between the two is one bit, which flash can clear in
// place: nothing is erased, so the entry of the image before stays whole.
void tryAgain() {
    if (!onTrial || triedAgain == thisImage()) return;
    static_assert(ESP_OTA_IMG_PENDING_VERIFY == 1 && ESP_OTA_IMG_NEW == 0, "one bit, from 1 to 0");
    const esp_partition_t* data = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
    for (uint32_t at = 0; data && at < data->size; at += data->erase_size) {
        esp_ota_select_entry_t entry;
        if (esp_partition_read(data, at, &entry, sizeof entry) != ESP_OK || entry.ota_state != ESP_OTA_IMG_PENDING_VERIFY) continue;
        const uint32_t state = ESP_OTA_IMG_NEW;
        if (esp_partition_write(data, at + offsetof(esp_ota_select_entry_t, ota_state), &state, sizeof state) == ESP_OK)
            triedAgain = thisImage();
    }
}

void describe(bool waits, char* out, size_t cap) {
    const esp_app_desc_t* d = esp_app_get_description();
    char id[17];
    for (int k = 0; k < 8; ++k) snprintf(id + 2 * k, 3, "%02x", d->app_elf_sha256[k]);
    char version[sizeof d->version];
    snprintf(version, sizeof version, "%s", d->version);
    for (char* c = version; *c; ++c)
        if (*c == '"' || *c == '\\' || (unsigned char)*c < 0x20) *c = '?';
    snprintf(out, cap, "{\"version\":\"%s\",\"id\":\"%s\",\"on_trial\":%s,\"protocol\":%u,\"beside\":true,\"waits\":%s,\"refused\":%s%s%s}",
             version, id, onTrial ? "true" : "false", (unsigned)gate::kProtocol, waits ? "true" : "false",
             error ? "\"" : "", error ? error : "null", error ? "\"" : "");
}

}  // namespace selfFlash
