#pragma once
#include <stdint.h>
namespace idf {
inline int64_t nowUs = 0;
}
inline int64_t esp_timer_get_time() { return idf::nowUs; }
