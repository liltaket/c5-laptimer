// common/erase_ahead.h on a flash partition.
#pragma once

#include "erase_ahead.h"
#include "esp_partition.h"
#include "esp_timer.h"

inline bool eraseTo(const esp_partition_t* part, EraseAhead& ahead, uint32_t end) {
    return ahead.to(end, [part](uint32_t at, uint32_t n, uint32_t* tookUs) {
        const int64_t t0 = esp_timer_get_time();
        const bool ok = esp_partition_erase_range(part, at, n) == ESP_OK;
        *tookUs = (uint32_t)(esp_timer_get_time() - t0);
        return ok;
    });
}
