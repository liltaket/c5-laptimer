#include "lap_log.h"

#include <atomic>
#include <new>

#include "c5lt.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "gps.h"
#include "lap_flash.h"
#include "lora.h"
#include "mode_log.h"
#include "ntp.h"
#include "race.h"
#include "wall_time.h"

namespace laplog {
namespace {

const char* kTag = "laps";

laps::Quiet theQuiet;
// Not before begin() has found the area: then nothing is saved.
std::atomic<laps::Saver*> saver{nullptr};
std::atomic<laps::Place> newestPlace{0};
SemaphoreHandle_t lock;   // around the saver, but for its askClear()
portMUX_TYPE toldLock = portMUX_INITIALIZER_UNLOCKED;
laps::Record toldDate;   // under toldLock; Kind::None: nobody has

class Timer : public laps::Source {
    uint16_t nextPass() override {
        const uint16_t next = lora::nextPass();
        return next ? next : 1;   // the link has not begun: no pass yet
    }
    bool pass(uint16_t number, laps::Record* out) override {
        gate::Pass p;
        if (!lora::keptPass(number, &p)) return false;
        *out = laps::passRecord(c5lt::bootId(), p.id, p.seat, p.ms, p.peak, p.mhz);
        return true;
    }
    bool roundAfter(const uint32_t* afterMs, laps::Record* out) override {
        racelogic::Round r;
        if (!race::roundAfter(afterMs, &r)) return false;
        *out = laps::roundRecord(c5lt::bootId(), r, false);
        return true;
    }
    bool roundEnd(uint32_t startMs, laps::Record* out) override {
        racelogic::Round r;
        if (!race::roundEnded(startMs, &r)) return false;
        *out = laps::roundRecord(c5lt::bootId(), r, true);
        return true;
    }
    bool date(laps::Record* out) override {
        const int64_t nowUs = esp_timer_get_time();
        int64_t utc;
        uint32_t errorMs;
        walltime::From from = walltime::From::Gps;
        if (gps::toUtcUs(nowUs, &utc)) utc /= 1000;
        else if (ntp::utc(nowUs, &utc, &errorMs)) from = walltime::From::Ntp;
        else {
            portENTER_CRITICAL(&toldLock);
            *out = toldDate;
            portEXIT_CRITICAL(&toldLock);
            return out->kind == laps::Kind::Date;
        }
        return laps::dateRecord(c5lt::bootId(), (uint32_t)(nowUs / 1000), utc, (uint8_t)from, out);
    }
    bool lent() override { return lora::lent(); }
} timer;

// What went wrong or right since the last look, once.
void tell(const laps::Saved& s) {
    static uint32_t failures = 0, lost = 0;
    static bool full = false, clearing = false;
    if (s.failures != failures) ESP_LOGE(kTag, "flash: %lu reads, writes or erases failed", (unsigned long)s.failures);
    if (s.full && !full) ESP_LOGE(kTag, "no erased room: laps wait for a moment when nobody flies");
    if (s.lost != lost && (lost == 0 || !s.full)) ESP_LOGE(kTag, "%lu laps of this start were not saved", (unsigned long)s.lost);
    if (clearing && !s.clearing) ESP_LOGW(kTag, "the saved laps are erased");
    failures = s.failures, lost = s.lost, full = s.full, clearing = s.clearing;
}

}  // namespace

void begin() {
    laps::Flash* flash = laps::area();
    laps::Saver* s = flash ? new (std::nothrow) laps::Saver : nullptr;
    lock = xSemaphoreCreateMutex();
    if (!flash) return;   // said
    if (!s || !lock) {
        ESP_LOGE(kTag, "no memory: laps are not saved");
        delete s;
        return;
    }
    const int64_t from = esp_timer_get_time();
    if (!s->begin(*flash, esp_random())) {
        ESP_LOGE(kTag, "the flash cannot be read: laps are not saved");
        delete s;
        return;
    }
    newestPlace = s->store().newest();
    saver = s;
    ESP_LOGW(kTag, "%u laps saved, room for %u, ready after %lu ms", s->saved().passes, s->store().room(),
             (unsigned long)((esp_timer_get_time() - from) / 1000));
}

uint16_t newStart() {
    laps::Saver* s = saver;
    uint16_t id;
    // One in 32,768 each, and at most some hundred there.
    do id = (uint16_t)(esp_random() | 1);
    while ((s && s->taken(id)) || modelog::taken(id));
    if (s) s->started(id);
    return id;
}

void poll() {
    laps::Saver* s = saver;
    if (!s) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    s->tick((uint32_t)(esp_timer_get_time() / 1000), timer, theQuiet.may());
    const laps::Saved now = s->saved();
    xSemaphoreGive(lock);
    newestPlace = now.newest;
    tell(now);
}

laps::Quiet& quiet() { return theQuiet; }
laps::Clock& clock() { return timer; }

bool works() { return saver.load(); }
laps::Place newest() { return newestPlace; }

bool page(laps::Place before, gate::SavedPage* out) {
    laps::Saver* s = saver;
    if (!s || xSemaphoreTake(lock, 0) != pdTRUE) return false;
    // Not read: no page at all. One that is too short would say that there is nothing more.
    *out = gate::SavedPage();
    const int n = s->store().run(before, out->records, gate::kSavedPerReply, &out->first);
    const laps::Saved now = s->saved();
    out->before = before;
    out->area = now.area;
    out->clearing = now.clearing;
    out->missing = now.waiting || now.lost;
    out->count = (uint8_t)n;
    xSemaphoreGive(lock);
    return n >= 0;
}

void told(const laps::Record& date) {
    portENTER_CRITICAL(&toldLock);
    toldDate = date;
    portEXIT_CRITICAL(&toldLock);
}

laps::Saved saved() {
    laps::Saver* s = saver;
    if (!s) return {};
    xSemaphoreTake(lock, portMAX_DELAY);
    const laps::Saved now = s->saved();
    xSemaphoreGive(lock);
    return now;
}

int before(laps::Place* at, laps::Record* out) {
    laps::Saver* s = saver;
    if (!s) return 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    const int got = s->store().before(at, out);
    xSemaphoreGive(lock);
    return got;
}

void clear(laps::Place upTo) {
    laps::Saver* s = saver;
    if (s) s->askClear(upTo);
}

}  // namespace laplog
