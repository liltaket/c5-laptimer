#pragma once
#include "esp_timer.h"
inline void vTaskDelay(unsigned ticks) { idf::nowUs += (int64_t)ticks * 1000; }
