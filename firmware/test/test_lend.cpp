// The scan steps aside for the tasks below it (src/lend.cpp), on one
// processor with FreeRTOS's rule: the ready task with the highest priority
// runs. A task above the scan becomes ready at every microsecond of it, for
// from nothing to several milliseconds.
#include "lend.h"

#include <stdio.h>

#include <initializer_list>

#include "c5lt.h"
#include "lend_stub.h"

static int checks = 0, fails = 0;
#define CHECK(c) (++checks, (c) ? (void)0 : (++fails, (void)printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c)))

namespace {

constexpr int64_t kCallUs = 3;   // each call takes so long
int64_t us = 0;
unsigned scan = c5lt::kScanPriority;
void (*callback)(void*) = nullptr;
int64_t alarm = 0;                 // 0: not armed
int64_t highAt = 0, highUs = 0;    // from when, and how long, that task runs
unsigned highPriority = 0;
int64_t webUs = 0;                 // what the web server has to do
int64_t webRan = 0;

// Everything above the scan that is ready, and what is below it once it has
// stepped aside, until the scan is the highest again.
void schedule() {
    for (;;) {
        if (alarm && us >= alarm && ESP_TASK_TIMER_PRIO > scan) {
            alarm = 0;
            callback(nullptr);
        } else if (highUs && us >= highAt && highPriority > scan) {
            --highUs, ++us;
        } else if (webUs && (unsigned)c5lt::kWebPriority > scan) {
            --webUs, ++us, ++webRan;
        } else {
            return;
        }
    }
}
void call() {
    for (int64_t i = 0; i < kCallUs; ++i) ++us, schedule();
}

}  // namespace

void checked(esp_err_t e) { CHECK(e == ESP_OK); }
TaskHandle_t xTaskGetCurrentTaskHandle() { return &scan; }
void vTaskPrioritySet(TaskHandle_t task, UBaseType_t priority) {
    CHECK(!task || task == &scan);
    if (scan != priority) scan = priority;
    // Of the scan itself a call; of the timer's task it is part of its own.
    if (!task) schedule(), call();
}
esp_err_t esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* out) {
    callback = args->callback;
    *out = &alarm;
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t, uint64_t forUs) {
    if (alarm) return -1;
    alarm = us + (int64_t)forUs;
    call();
    return ESP_OK;
}
esp_err_t esp_timer_stop(esp_timer_handle_t) {
    const bool armed = alarm;
    alarm = 0;
    call();
    return armed ? ESP_OK : -1;
}
int64_t esp_timer_get_time() { return us; }

int main() {
    lend::begin();
    int64_t most = 0, longest = 0;
    for (unsigned priority : {11u, 15u, 18u, 23u})
        for (int64_t web : {int64_t(0), int64_t(200), int64_t(50000)})
            for (int64_t lasts : {0, 1, 500, 990, 999, 1000, 1001, 1500, 5000})
                for (int64_t after = 0; after < 40; ++after) {
                    us += 10000;
                    webUs = web, webRan = 0;
                    highPriority = priority, highAt = us + after, highUs = lasts;
                    const int64_t from = us;
                    lend::now();
                    CHECK(scan == (unsigned)c5lt::kScanPriority && !alarm);
                    CHECK(webRan <= c5lt::kLendUs && (webRan || !web || lasts > 900));
                    CHECK(web || us - from <= lasts + 6 * kCallUs);   // none is ready: on at once
                    if (webRan > most) most = webRan;
                    if (us - from - lasts > longest) longest = us - from - lasts;
                    highUs = 0;
                }
    printf("  the tasks below the scan ran %lld us at most in one turn, the scan waited %lld us for it\n", (long long)most, (long long)longest);
    CHECK(most > c5lt::kLendUs * 9 / 10);
    printf("test_lend: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
