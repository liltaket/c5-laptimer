// PC test: src/race.cpp with two tasks in it at once. Whatever one task asks,
// another runs in between, at every place where the first has given back the
// lock.
#include <stdio.h>

#include <functional>
#include <vector>

#include "gate_link.h"
#include "leds.h"
#include "race.h"
#include "race_stub.h"

static int checks = 0, fails = 0;
static void check(bool good, const char* what, int line, int place) {
    ++checks;
    if (good) return;
    ++fails;
    printf("  FAIL %s, with the other task at place %d (%s:%d)\n", what, place, __FILE__, line);
}

static int64_t clockUs = 5000000;
int64_t esp_timer_get_time() { return clockUs; }

uint32_t esp_random() { return 4; }
// The storage: nothing in it at the start. The format comes last (race.cpp).
static std::vector<uint8_t> stored;
static bool storageFails = false;
esp_err_t nvs_open(const char*, nvs_open_mode_t, nvs_handle_t* h) { return *h = 1, ESP_OK; }
void nvs_close(nvs_handle_t) {}
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
esp_err_t nvs_set_blob(nvs_handle_t, const char*, const void* d, size_t n) {
    if (storageFails) return ESP_FAIL;
    stored.assign((const uint8_t*)d, (const uint8_t*)d + n);
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t, const char*, void*, size_t*) { return ESP_ERR_NVS_NOT_FOUND; }
static bool isStored(const racelogic::Format& f) {
    racelogic::Format s;
    if (stored.size() < sizeof s) return false;
    memcpy(&s, stored.data() + stored.size() - sizeof s, sizeof s);
    return s == f;
}

// The start timer: due at dueUs, 0 none.
static int64_t dueUs = 0;
static void (*startSignal)(void*);
esp_err_t esp_timer_create(const esp_timer_create_args_t* a, esp_timer_handle_t* out) {
    startSignal = a->callback;
    *out = (esp_timer_handle_t)&dueUs;
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t, uint64_t us) {
    if (dueUs) return -1;
    dueUs = clockUs + (int64_t)us;
    return ESP_OK;
}
esp_err_t esp_timer_stop(esp_timer_handle_t) {
    const bool ran = dueUs != 0;
    dueUs = 0;
    return ran ? ESP_OK : -1;
}

namespace leds {
void raceState(uint8_t) {}
static uint32_t shown = 0;   // the start they get ready for, 0 none
void raceStaged(uint32_t startMs) { shown = startMs; }
void raceCalledOff() { shown = 0; }
}  // namespace leds

// The other task's turn: once, when the lock is given back for the place-th time.
static std::function<void()> other;
static int place = -1;
void taskSwitch() {
    if (place < 0 || place--) return;
    other();
}
// Runs ask() with then() at every place there is, each time after ready().
static void atEveryPlace(std::function<void()> ready, std::function<void()> ask, std::function<void()> then,
                         std::function<void(int)> judge) {
    for (int at = 0;; ++at) {
        place = -1;
        ready();
        other = then;
        place = at;
        ask();
        const bool ran = place < 0;
        place = -1;
        if (!ran) return;   // no more places
        judge(at);
    }
}

static uint32_t stagedAt() {
    uint8_t state;
    uint32_t startMs;
    race::snapshot(&state, &startMs);
    return state == gate::kRaceStopped ? 0 : startMs;
}

int main() {
    race::begin();

    // A stop meant for one round, while the next one is staged.
    uint32_t first = 0, second = 0;
    bool stopped = false;
    atEveryPlace(
        [&] {
            race::stop();
            clockUs += 10000000;
            race::start(3000);
            first = stagedAt();
        },
        [&] { stopped = race::stop(&first); },
        [&] {
            race::stop();
            clockUs += 1000;
            race::start(5000);
            second = stagedAt();
        },
        [&](int at) {
            check(second && second != first, "the other round was staged", __LINE__, at);
            check(stagedAt() == second, "a stop leaves the round it does not mean", __LINE__, at);
            check(dueUs / 1000 == second && leds::shown == second, "and its start signal", __LINE__, at);
            clockUs = dueUs;
            dueUs = 0;
            startSignal(nullptr);
            race::View v;
            race::view(v);
            check(v.state == racelogic::State::Running, "which starts on time", __LINE__, at);
        });
    race::stop();

    // Two starts at once, the page's and a base station's: the round that is
    // staged in the end starts on time.
    atEveryPlace(
        [&] {
            race::stop();
            clockUs += 10000000;
        },
        [&] { race::start(3000); },
        [&] {
            race::stop();
            clockUs += 1000;
            race::start(5000);
        },
        [&](int at) {
            check(stagedAt() && dueUs / 1000 == stagedAt(), "the start signal is the staged round's", __LINE__, at);
            check(leds::shown == stagedAt(), "and what the LEDs get ready for", __LINE__, at);
        });
    race::stop();

    // A base station's LiveTime race not heard of for long, and heard of again.
    atEveryPlace(
        [&] {
            race::setLinkLapRFRace(1);
            clockUs += (int64_t)(gate::kLapRFRaceForgetMs + 1000) * 1000;
        },
        [] { race::poll(); }, [] { race::setLinkLapRFRace(2); },
        [&](int at) { check(race::lapRFRace() == 2, "the race heard of again runs", __LINE__, at); });
    race::setLinkLapRFRace(1);
    clockUs += (int64_t)(gate::kLapRFRaceForgetMs + 1000) * 1000;
    race::poll();
    check(race::lapRFRace() == 0, "one that is not is forgotten", __LINE__, -1);

    // A guest's format is the guest's alone, whatever another task does while
    // the timer changes hands.
    racelogic::Format mine, theirs;
    mine.laps = 7;
    theirs.laps = 12;
    theirs.autoS = 10;
    race::setFormat(mine);
    race::guest(true);   // before it was saved
    race::setFormat(theirs);
    race::poll();
    check(race::format() == theirs && isStored(mine), "the owner's is saved, the guest's in force", __LINE__, -1);
    race::guest(false);
    race::poll();
    check(race::format() == mine && isStored(mine), "and the owner's again afterwards", __LINE__, -1);
    const auto afterwards = [&](int at) {
        race::poll();
        check(isStored(mine), "the owner's stays saved", __LINE__, at);
        race::stop();
        race::poll();
        check(race::format() == mine && isStored(mine), "and is in force when the round is over", __LINE__, at);
        clockUs += 20000000;
        race::poll();
        check(!stagedAt(), "with no round of itself", __LINE__, at);
    };
    const auto theGuest = [&] {
        race::stop();
        race::guest(false);
        race::poll();
        race::guest(true);
        race::setFormat(theirs);
    };
    atEveryPlace(theGuest, [] { race::guest(false); }, [] { race::start(3000); }, afterwards);
    atEveryPlace(theGuest, [] { race::guest(false); }, [] { race::poll(); }, afterwards);
    atEveryPlace(theGuest, [] { race::poll(); }, [] { race::guest(false); }, afterwards);
    atEveryPlace(
        [&] {
            theGuest();
            race::start(0);
            clockUs += 1000;
            race::poll();
        },
        [] { race::guest(false); }, [] { race::stop(); }, afterwards);

    // The guest's round goes on under the guest's rules, and no other follows it.
    theGuest();
    race::start(0);
    clockUs += 1000;
    race::poll();
    race::guest(false);
    race::poll();
    check(race::format() == theirs && isStored(mine), "the round that runs keeps its format", __LINE__, -1);
    clockUs += (int64_t)(theirs.mins + 1) * 60000000;
    race::poll();
    check(race::format() == mine && !race::active(), "the owner's holds after it, and no round follows", __LINE__, -1);

    // The owner's auto-start ends when a guest comes.
    racelogic::Format again = mine;
    again.autoS = 10;
    race::setFormat(again);
    race::start(0);
    clockUs += (int64_t)(again.mins + 1) * 60000000;
    race::poll();
    check(race::active(), "a round of the owner's is to follow", __LINE__, -1);
    race::guest(true);
    check(!race::active() && race::format() == again, "but not in the guest's turn", __LINE__, -1);

    // What could not be saved is tried again, also in the guest's turn.
    race::guest(false);
    storageFails = true;
    race::setFormat(mine);
    race::poll();
    race::guest(true);
    race::setFormat(theirs);
    race::poll();
    storageFails = false;
    race::poll();
    check(isStored(mine), "the owner's is saved when it can be", __LINE__, -1);
    race::guest(false);

    printf("test_race_tasks: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
