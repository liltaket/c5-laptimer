// PC test: the scan's turns for the tasks below it (src/scan_lend.cpp), with
// a page's task that always has work, and with tasks above the scan that hold
// it up for longer than a turn, at each place there is.
#include <stdio.h>

#include "c5lt.h"
#include "lend_stub.h"
#include "scan_lend.h"

static int checks = 0, fails = 0;
static void check(bool good, const char* what, int line, int place) {
    ++checks;
    if (good) return;
    ++fails;
    printf("  FAIL %s, held up at place %d (%s:%d)\n", what, place, __FILE__, line);
}

// The processor: a task below the scan is ready all the time, so the scan
// goes on only once its priority is up again.
static int64_t clockUs = 1000000, dueUs = 0;   // the timer's, 0 none
static void (*fired)(void*);
static unsigned scanPriority = c5lt::kScanPriority;
static int places = 0, heldAt = -1;
constexpr int64_t kNever = 5000000;   // the watchdog's

static void timers() {
    if (!dueUs || clockUs < dueUs) return;
    dueUs = 0;
    fired(nullptr);
}
// Where the scan can be interrupted.
static void place() {
    clockUs += 2;
    if (places++ == heldAt) clockUs += 3 * c5lt::kLendUs;   // by a task above it
    timers();
    for (const int64_t from = clockUs; scanPriority < (unsigned)c5lt::kWebPriority && clockUs - from < kNever; clockUs += 10) timers();
}

int64_t esp_timer_get_time() { return clockUs; }
esp_err_t esp_timer_create(const esp_timer_create_args_t* a, esp_timer_handle_t* out) {
    fired = a->callback;
    *out = nullptr;
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t, uint64_t us) {
    if (dueUs) return -1;
    dueUs = clockUs + (int64_t)us;
    return ESP_OK;
}
esp_err_t esp_timer_stop(esp_timer_handle_t) {
    place();
    const bool ran = dueUs != 0;
    dueUs = 0;
    return ran ? ESP_OK : -1;
}
void esp_task_wdt_reset() { place(); }
void setPriority(UBaseType_t p) {
    if (p < scanPriority) place();   // before it takes effect
    scanPriority = p;
    if (p < (unsigned)c5lt::kScanPriority) place();
}
UBaseType_t priority() { return scanPriority; }

int main() {
    lend::begin();
    int most = 0;
    for (heldAt = -1; heldAt <= most; ++heldAt) {
        places = 0;
        for (int turn = 0; turn < 3; ++turn) {
            int64_t slice = clockUs;
            lend::ifDue(slice);
            check(slice == clockUs, "no turn before it is due", __LINE__, heldAt);
            clockUs += c5lt::kScanSliceUs;
            const int64_t from = clockUs;
            lend::ifDue(slice);
            const int64_t took = clockUs - from;
            check(took >= c5lt::kLendUs, "the others get their turn", __LINE__, heldAt);
            check(took < 6 * c5lt::kLendUs, "and the scan its own back", __LINE__, heldAt);
            check(scanPriority == (unsigned)c5lt::kScanPriority && !dueUs && slice == clockUs, "all as before", __LINE__, heldAt);
        }
        if (heldAt < 0) most = places;
    }
    printf("test_scan_lend: %d places, %d checks, %d failed\n", most, checks, fails);
    return fails ? 1 : 0;
}
