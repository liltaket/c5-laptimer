#include "lap_flash.h"

#include "esp_flash.h"
#include "esp_log.h"
#include "esp_partition.h"

namespace laps {
namespace {

// The 128 kB behind the last partition of partitions.csv, to the end of the
// 4 MB inside the chip. Not in the table: an update cannot change that, and
// the timers in use shall have it too. The build checks this against
// partitions.csv (tools/lap_area.py reads these two lines), and ESP-IDF
// refuses an area that meets any partition in the timer's own table, and
// checks the limits of every read, write and erase.
constexpr uint32_t kFrom = 0x3E0000;
constexpr uint32_t kSize = 0x20000;
static_assert(kFrom % kBlock == 0 && kSize % kBlock == 0 && kSize / kBlock >= kMinBlocks && kSize / kBlock <= kMaxBlocks);

class Part : public Flash {
public:
    explicit Part(const esp_partition_t* p) : p_(p) {}
    uint32_t size() const override { return p_->size; }
    bool read(uint32_t at, void* out, size_t n) override { return esp_partition_read(p_, at, out, n) == ESP_OK; }
    bool write(uint32_t at, const void* p, size_t n) override { return esp_partition_write(p_, at, p, n) == ESP_OK; }
    bool erase(uint32_t at) override { return esp_partition_erase_range(p_, at, kBlock) == ESP_OK; }

private:
    const esp_partition_t* p_;
};

}  // namespace

Flash* area() {
    const esp_partition_t* p = nullptr;
    const esp_err_t e = esp_partition_register_external(esp_flash_default_chip, kFrom, kSize, "laps", ESP_PARTITION_TYPE_DATA,
                                                        ESP_PARTITION_SUBTYPE_DATA_UNDEFINED, &p);
    if (e != ESP_OK || !p) {
        ESP_LOGE("laps", "no room on flash for laps: %s", esp_err_to_name(e));
        return nullptr;
    }
    static Part part(p);
    return &part;
}

}  // namespace laps
