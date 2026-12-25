#include "mode_log.h"

#include <atomic>
#include <new>
#include <type_traits>

#include "c5lt.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lap_flash.h"
#include "lap_log.h"
#include "power.h"
#include "rest.h"
#include "saving.h"

namespace modelog {
namespace {

const char* kTag = "modes";

RTC_NOINIT_ATTR modes::Kept kept;
static_assert(std::is_trivially_default_constructible<modes::Kept>::value, "or each start clears it");

// Not before begin() has the area and the start its number.
std::atomic<modes::Saver*> saver{nullptr};
SemaphoreHandle_t lock;             // around the saver
std::atomic<uint16_t> wokeBy{0};    // Why, and the seat << 8

uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

modes::Why ended() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON:
        case ESP_RST_BROWNOUT: return modes::Why::PowerLost;
        case ESP_RST_SW: return modes::Why::Restart;
        case ESP_RST_PANIC:
        case ESP_RST_INT_WDT:
        case ESP_RST_TASK_WDT:
        case ESP_RST_WDT: return modes::Why::Crash;
        default: return modes::Why::None;
    }
}

modes::Now look() {
    hw::Power p;
    power::snapshot(p);
    modes::Now n;
    modes::Battery& b = n.battery;
    if (p.batMv.known && p.battery.known && p.battery.value) b.mv = (uint16_t)p.batMv.value;
    if (p.batPct.known) b.pct = p.batPct.value;
    if (p.tempC.known) b.haveTemp = true, b.tempC = (int)(p.tempC.value + (p.tempC.value < 0 ? -0.5f : 0.5f));
    n.savings = plan::savings(saving::parts());
    b.charging = p.charge == hw::Charge::Pre || p.charge == hw::Charge::Fast;
    switch (p.source) {
        case hw::Source::Unknown: break;
        case hw::Source::Poe: n.mode = modes::Mode::Cable, n.why = modes::Why::Poe; break;
        case hw::Source::Usb: n.mode = modes::Mode::Cable, n.why = modes::Why::Usb; break;
        case hw::Source::Battery:
            if (p.turningOff) {
                n.mode = modes::Mode::Off, n.why = modes::Why::Asked;
            } else if (rest::active()) {
                n.mode = modes::Mode::Rest, n.why = modes::Why::Idle;
            } else {
                const uint16_t by = wokeBy;
                n.mode = modes::Mode::Awake, n.why = (modes::Why)(by & 0xFF), n.seat = (uint8_t)(by >> 8);
            }
    }
    return n;
}

// Locked for one look at a time, never while an answer goes out: poll() waits
// for the lock, and the battery guard runs in its task.
class Mine : public modejson::Log {
public:
    explicit Mine(laps::Store& store) : store_(store) {}
    int read(laps::Place before, laps::Placed* out, unsigned n) override {
        xSemaphoreTake(lock, portMAX_DELAY);
        unsigned k = 0;
        int got = 1;
        while (k < n && (got = store_.before(&before, &out[k].r)) > 0) out[k++].at = before;
        xSemaphoreGive(lock);
        return got < 0 ? -1 : (int)k;
    }
    bool all(void (*f)(void*, laps::Place, const laps::Record&), void* me) override {
        xSemaphoreTake(lock, portMAX_DELAY);
        const bool ok = store_.all(f, me);
        xSemaphoreGive(lock);
        return ok;
    }

private:
    laps::Store& store_;
};

}  // namespace

void begin() {
    laps::Flash* flash = laps::modesArea();
    modes::Saver* s = flash ? new (std::nothrow) modes::Saver : nullptr;
    lock = xSemaphoreCreateMutex();
    if (!flash) return;   // said
    if (!s || !lock || !s->begin(*flash, esp_random(), &kept)) {
        ESP_LOGE(kTag, "%s: the power modes are not saved", s && lock ? "the flash cannot be read" : "no memory");
        delete s;
        return;
    }
    // The start's number is to be new here too: taken() needs the saver.
    saver = s;
    const uint16_t start = c5lt::bootId();
    xSemaphoreTake(lock, portMAX_DELAY);
    s->started(start, ended());
    xSemaphoreGive(lock);
}

bool taken(uint16_t start) {
    modes::Saver* s = saver;
    if (!s) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    const bool is = s->taken(start);
    xSemaphoreGive(lock);
    return is;
}

void poll() {
    modes::Saver* s = saver;
    if (!s) return;
    const modes::Now now = look();
    static uint32_t failures = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    s->tick(nowMs(), now, laplog::clock(), laplog::quiet().may());
    const uint32_t failed = s->store().failures();
    xSemaphoreGive(lock);
    if (failed != failures) ESP_LOGE(kTag, "flash: %lu reads, writes or erases failed", (unsigned long)failed);
    failures = failed;
}

void woke(modes::Why why, uint8_t seat) { wokeBy = (uint16_t)((uint8_t)why | seat << 8); }

void flat(int batteryMv) {
    modes::Saver* s = saver;
    if (!s) return;
    modes::Battery b = look().battery;
    b.mv = (uint16_t)batteryMv;
    if (xSemaphoreTake(lock, pdMS_TO_TICKS(20)) != pdTRUE) return;
    s->flat(nowMs(), b);
    xSemaphoreGive(lock);
}

bool works() { return saver.load(); }

bool page(laps::Place before, gate::SavedPage* out) {
    modes::Saver* s = saver;
    if (!s || xSemaphoreTake(lock, 0) != pdTRUE) return false;
    *out = gate::SavedPage();
    const int n = s->store().run(before, out->records, gate::kSavedPerReply, &out->first);   // as in lap_log.cpp
    out->before = before;
    out->area = s->store().area();
    out->missing = s->missing();
    out->count = (uint8_t)n;
    xSemaphoreGive(lock);
    return n >= 0;
}

bool answer(long before, modejson::Out& out) {
    modejson::Head head;
    modes::Saver* s = saver;
    if (!s) return modejson::answer(nullptr, head, before, out);
    xSemaphoreTake(lock, portMAX_DELAY);
    head.all = !s->missing();
    head.newest = s->store().newest();
    xSemaphoreGive(lock);
    head.seen = true;
    head.start = c5lt::bootId();
    head.seenMs = nowMs();
    Mine mine(s->store());
    return modejson::answer(&mine, head, before, out);
}

}  // namespace modelog
