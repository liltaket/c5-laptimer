// One input pin with an interrupt handler installed, as the hardware and
// ESP-IDF's interrupt service treat it: the service clears the latched
// status and runs the handler, so a level interrupt on a pin that still has
// that level fires again at once and nothing else ever runs.
#pragma once
typedef int gpio_num_t;
enum gpio_int_type_t { GPIO_INTR_DISABLE, GPIO_INTR_POSEDGE, GPIO_INTR_HIGH_LEVEL };
namespace idf {
struct Pin {
    gpio_int_type_t type = GPIO_INTR_POSEDGE;
    bool interrupt = true;   // the handler's, on since lora.cpp added it
    bool wakeup = false;
    bool level = false;
    int storms = 0;          // times the interrupt could never have ended
    void check() {
        if (interrupt && type == GPIO_INTR_HIGH_LEVEL && level) ++storms;
    }
};
inline Pin pin;
}  // namespace idf
inline int gpio_sleep_sel_dis(gpio_num_t) { return 0; }
inline int gpio_wakeup_enable(gpio_num_t, gpio_int_type_t type) {
    idf::pin.type = type;
    idf::pin.wakeup = true;
    idf::pin.check();
    return 0;
}
inline int gpio_wakeup_disable(gpio_num_t) {
    idf::pin.wakeup = false;
    return 0;
}
inline int gpio_set_intr_type(gpio_num_t, gpio_int_type_t type) {
    idf::pin.type = type;
    idf::pin.check();
    return 0;
}
inline int gpio_intr_enable(gpio_num_t) {
    idf::pin.interrupt = true;
    idf::pin.check();
    return 0;
}
inline int gpio_intr_disable(gpio_num_t) {
    idf::pin.interrupt = false;
    return 0;
}
