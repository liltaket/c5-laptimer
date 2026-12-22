#include "restart.h"

#include "c5lt.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "leds.h"
#include "timing.h"

namespace c5lt {
namespace {

// A restart on purpose, not a failed start: the next start is a normal one.
void restart(void*) {
    markGood();
    esp_restart();
}

}  // namespace

bool restartNow() {
    static esp_timer_handle_t timer;
    esp_timer_create_args_t args = {};
    args.callback = restart;
    args.name = "restart";
    if (!timer && esp_timer_create(&args, &timer) != ESP_OK) return false;
    esp_timer_stop(timer);   // asked twice: a second from now
    if (esp_timer_start_once(timer, 1000 * 1000) != ESP_OK) return false;
    leds::fadeOut();
    return true;
}

const char* restartSoon() {
    if (timing::raceRunning()) return "not while a round is staged or runs";
    if (eth::updating()) return "not during a firmware update";
    if (!restartNow()) return "no memory for it, try again";
    ESP_LOGW("restart", "asked for by a user");
    return nullptr;
}

}  // namespace c5lt
