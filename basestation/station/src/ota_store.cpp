#include "ota_store.h"

#include <string.h>

#include "esp_partition.h"

namespace otaStore {
namespace {

constexpr uint32_t kSector = 4096;
constexpr uint32_t kDataAt = kSector;   // the package, after the header's sector
constexpr uint8_t kMagic[4] = {'C', '5', 'P', 'K'};

const esp_partition_t* part(const void* p) { return static_cast<const esp_partition_t*>(p); }

}  // namespace

bool Store::begin() {
    partition_ = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
    if (!partition_) return false;
    uint8_t head[8];
    size_ = 0;
    if (esp_partition_read(part(partition_), 0, head, sizeof head) == ESP_OK && !memcmp(head, kMagic, 4)) {
        uint32_t n;
        memcpy(&n, head + 4, 4);
        if (n <= capacity()) size_ = n;
    }
    return true;
}

uint32_t Store::capacity() const { return partition_ ? part(partition_)->size - kDataAt : 0; }

bool Store::read(uint32_t at, uint8_t* out, size_t n) {
    if (!partition_ || writing_ || at + n > size_ || at + n < at) return false;
    return esp_partition_read(part(partition_), kDataAt + at, out, n) == ESP_OK;
}

bool Store::writeBegin() {
    size_ = written_ = 0;
    erased_ = kDataAt;
    failed_ = false;
    writing_ = true;
    // The header first: a restart halfway leaves no package, not half of one.
    return partition_ && esp_partition_erase_range(part(partition_), 0, kSector) == ESP_OK;
}

bool Store::write(const uint8_t* p, size_t n, const char** why) {
    if (!writing_ || failed_) return *why = "upload not started", false;
    if (written_ + n > capacity()) return failed_ = true, *why = "the package is larger than the base station keeps", false;
    uint32_t end = kDataAt + written_ + (uint32_t)n;
    while (erased_ < end) {
        if (esp_partition_erase_range(part(partition_), erased_, kSector) != ESP_OK)
            return failed_ = true, *why = "flash erase failed", false;
        erased_ += kSector;
    }
    if (esp_partition_write(part(partition_), kDataAt + written_, p, n) != ESP_OK)
        return failed_ = true, *why = "flash write failed", false;
    written_ += (uint32_t)n;
    return true;
}

bool Store::writeFinish(const char** why) {
    if (!writing_) return *why = "upload not started", false;
    writing_ = false;
    if (failed_) return *why = "the upload failed", false;
    uint8_t head[8];
    memcpy(head, kMagic, 4);
    memcpy(head + 4, &written_, 4);
    if (esp_partition_write(part(partition_), 0, head, sizeof head) != ESP_OK) return *why = "flash write failed", false;
    size_ = written_;
    return true;
}

}  // namespace otaStore
