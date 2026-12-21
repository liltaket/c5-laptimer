#pragma once
#include "driver/gpio.h"
#include "esp_timer.h"
namespace idf {
inline uint64_t napUs = 0;
inline int64_t packetUs = -1;   // a packet raises the pin then; -1: none
}  // namespace idf
inline int esp_sleep_enable_timer_wakeup(uint64_t us) {
    idf::napUs = us;
    return 0;
}
inline int esp_sleep_enable_gpio_wakeup() { return 0; }
inline int esp_light_sleep_start() {
    int64_t end = idf::nowUs + (int64_t)idf::napUs;
    if (idf::packetUs >= 0 && idf::packetUs <= end) {
        if (idf::packetUs > idf::nowUs && idf::pin.wakeup) end = idf::packetUs;
        idf::pin.level = true;
        idf::packetUs = -1;
    }
    idf::nowUs = end;
    idf::pin.check();
    return 0;
}
