#include "lap_part.h"

#include "esp_partition.h"
#include "voice_flash.h"

namespace lapPart {
namespace {

using namespace voiceFlash;

class Part : public laps::Flash {
public:
    explicit Part(const esp_partition_t* p) : p_(p) {}
    uint32_t size() const override { return kLapsSize; }
    bool read(uint32_t at, void* out, size_t n) override { return in(at, n) && esp_partition_read(p_, kLapsOffset + at, out, n) == ESP_OK; }
    bool write(uint32_t at, const void* p, size_t n) override { return in(at, n) && esp_partition_write(p_, kLapsOffset + at, p, n) == ESP_OK; }
    bool erase(uint32_t at) override { return in(at, laps::kBlock) && esp_partition_erase_range(p_, kLapsOffset + at, laps::kBlock) == ESP_OK; }

private:
    static bool in(uint32_t at, size_t n) { return at <= kLapsSize && n <= kLapsSize - at; }
    const esp_partition_t* p_;
};
static_assert(kLapsSize % laps::kBlock == 0 && kLapsSize / laps::kBlock >= laps::kMinBlocks);

}  // namespace

laps::Flash* area() {
    const esp_partition_t* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
    if (!p || p->size < kRegionEnd) return nullptr;
    static Part part(p);
    return &part;
}

}  // namespace lapPart
