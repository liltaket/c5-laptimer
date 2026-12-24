#include "lap_part.h"

#include "esp_core_dump.h"
#include "esp_partition.h"
#include "lap_copy.h"
#include "voice_flash.h"

namespace lapPart {
namespace {

using namespace voiceFlash;

class Part : public laps::Flash {
public:
    constexpr Part(uint32_t from, uint32_t size) : from_(from), size_(size) {}
    bool begin(const esp_partition_t* p) { return p_ = p; }
    uint32_t size() const override { return size_; }
    bool read(uint32_t at, void* out, size_t n) override { return in(at, n) && esp_partition_read(p_, from_ + at, out, n) == ESP_OK; }
    bool write(uint32_t at, const void* p, size_t n) override { return in(at, n) && esp_partition_write(p_, from_ + at, p, n) == ESP_OK; }
    bool erase(uint32_t at) override { return in(at, laps::kBlock) && esp_partition_erase_range(p_, from_ + at, laps::kBlock) == ESP_OK; }

private:
    bool in(uint32_t at, size_t n) const { return at <= size_ && n <= size_ - at; }
    const uint32_t from_, size_;
    const esp_partition_t* p_ = nullptr;
};
constexpr uint32_t kDumpSize = 0x10000, kModesSize = 0x4000, kModesOffset = kDumpSize - kModesSize;
static_assert(kModesSize / laps::kBlock >= laps::kMinBlocks);

Part part(kLapsOffset, kLapsSize), modesPart(kModesOffset, kModesSize), keptPart(kKeptOffset, kKeptSize);
static_assert(kLapsSize % laps::kBlock == 0 && kLapsSize / laps::kBlock >= laps::kMinBlocks);
static_assert(kLapsSize / laps::kBlock <= base::LapCopy::kMostBlocks && kModesSize / laps::kBlock <= base::LapCopy::kMostBlocks);

}  // namespace

namespace {
laps::Flash* inVoice(Part& part) {
    const esp_partition_t* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
    return p && p->size >= kRegionEnd && part.begin(p) ? &part : nullptr;
}
}  // namespace

laps::Flash* area() { return inVoice(part); }
laps::Flash* keptArea() { return inVoice(keptPart); }

laps::Flash* modesArea() {
    const esp_partition_t* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, nullptr);
    size_t at, size;
    if (!p || p->size != kDumpSize) return nullptr;
    if (esp_core_dump_image_get(&at, &size) == ESP_OK && size > kModesOffset) return nullptr;
    return modesPart.begin(p) ? &modesPart : nullptr;
}

}  // namespace lapPart
