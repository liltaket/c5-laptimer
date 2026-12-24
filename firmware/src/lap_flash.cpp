#include "lap_flash.h"

#include "esp_flash.h"
#include "esp_log.h"
#include "esp_partition.h"

namespace laps {
namespace {

// The 128 kB behind the last partition of partitions.csv, to the end of the
// 4 MB inside the chip. Not in the table: an update cannot change that, and
// the timers in use shall have it too. The build checks this against
// partitions.csv (tools/lap_area.py reads these lines), and ESP-IDF
// refuses an area that meets any partition in the timer's own table, and
// checks the limits of every read, write and erase.
constexpr uint32_t kFrom = 0x3E0000;
constexpr uint32_t kSize = 0x20000;
// The same for the power modes: the 56 kB between phy_init and ota_0, which
// is there because an app begins at a multiple of 64 kB.
constexpr uint32_t kModesFrom = 0x12000;
constexpr uint32_t kModesSize = 0xE000;
constexpr bool fits(uint32_t from, uint32_t size) {
    return from % kBlock == 0 && size % kBlock == 0 && size / kBlock >= kMinBlocks && size / kBlock <= kMaxBlocks;
}
static_assert(fits(kFrom, kSize) && fits(kModesFrom, kModesSize));

class Part : public Flash {
public:
    explicit Part(const esp_partition_t* p) : p_(p) {}
    bool there() const { return p_; }
    uint32_t size() const override { return p_->size; }
    bool read(uint32_t at, void* out, size_t n) override { return esp_partition_read(p_, at, out, n) == ESP_OK; }
    bool write(uint32_t at, const void* p, size_t n) override { return esp_partition_write(p_, at, p, n) == ESP_OK; }
    bool erase(uint32_t at) override { return esp_partition_erase_range(p_, at, kBlock) == ESP_OK; }

private:
    const esp_partition_t* p_;
};

const esp_partition_t* add(uint32_t from, uint32_t size, const char* name) {
    const esp_partition_t* p = nullptr;
    const esp_err_t e = esp_partition_register_external(esp_flash_default_chip, from, size, name, ESP_PARTITION_TYPE_DATA,
                                                        ESP_PARTITION_SUBTYPE_DATA_UNDEFINED, &p);
    if (e == ESP_OK && p) return p;
    ESP_LOGE(name, "no room on flash for the %s: %s", name, esp_err_to_name(e));
    return nullptr;
}

}  // namespace

Flash* area() {
    static Part part(add(kFrom, kSize, "laps"));
    return part.there() ? &part : nullptr;
}

Flash* modesArea() {
    static Part part(add(kModesFrom, kModesSize, "modes"));
    return part.there() ? &part : nullptr;
}

}  // namespace laps
