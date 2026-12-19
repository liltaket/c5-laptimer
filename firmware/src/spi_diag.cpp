// C5 lap timer board: why SPI transfers to the W5500 fail. The Ethernet
// driver logs only "spi transmit failed", without the error. The link wraps
// spi_device_polling_transmit() (-Wl,--wrap, src/CMakeLists.txt) for every
// caller; on this board that is the W5500 alone (lora.cpp reaches the SX1281
// through spi_device_transmit, which this does not wrap). A
// failure goes to the log (/log, kept across a crash) with the error and the
// DMA-capable memory left at that moment: no more than one line every 10 s,
// with the count of those not shown.
#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

namespace {
constexpr int64_t kEveryUs = 10LL * 1000000;
int64_t lastShown = -kEveryUs;
unsigned failures = 0, shownAt = 0;
}  // namespace

extern "C" esp_err_t __real_spi_device_polling_transmit(spi_device_handle_t handle, spi_transaction_t* trans);

extern "C" esp_err_t __wrap_spi_device_polling_transmit(spi_device_handle_t handle, spi_transaction_t* trans) {
    esp_err_t e = __real_spi_device_polling_transmit(handle, trans);
    if (e == ESP_OK) return e;
    ++failures;
    int64_t now = esp_timer_get_time();
    if (now - lastShown >= kEveryUs) {
        ESP_LOGE("spi", "W5500 transfer failed: %s (0x%x), %s %u bytes; DMA memory free %u, largest %u; %u failures (%u not shown)",
                 esp_err_to_name(e), (unsigned)e, trans && trans->rx_buffer ? "read" : "write",
                 trans ? (unsigned)(trans->length / 8) : 0u, (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA), failures, failures - shownAt - 1);
        lastShown = now;
        shownAt = failures;
    }
    return e;
}
