// PC test: src/lap_log.cpp, the saved laps' way from the link's kept passes to
// the flash, over more passes in one start than their 16-bit number has.
#include <stdio.h>

#include "c5lt.h"
#include "esp_timer.h"
#include "fake_lap_flash.h"
#include "gps.h"
#include "lap_flash.h"
#include "lap_log.h"
#include "lora.h"
#include "mode_log.h"
#include "ntp.h"
#include "race.h"

static int checks = 0, fails = 0;
#define CHECK(c) (++checks, (c) ? (void)0 : (++fails, (void)printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c)))

static int64_t nowUs = 0;
static uint16_t boot = 0;
static gate::Station* station = nullptr;   // null: the link has not begun
constexpr unsigned kPasses = 66000;
int64_t esp_timer_get_time() { return nowUs; }
uint32_t esp_random() { return 4711; }
uint16_t c5lt::bootId() { return boot; }
laps::Flash* laps::area() {
    static FakeFlash flash(32);
    return &flash;
}
namespace lora {
uint16_t nextPass() { return station ? station->next() : 1; }
bool keptPass(uint16_t id, gate::Pass* out) {
    const gate::Pass* p = station ? station->kept(id) : nullptr;
    if (p) *out = *p;
    return p;
}
bool guest() { return false; }
}  // namespace lora
bool gps::toUtcUs(int64_t, int64_t*, uint32_t*) { return false; }
bool ntp::utc(int64_t, int64_t*, uint32_t*) { return false; }
bool modelog::taken(uint16_t) { return false; }
bool race::roundAfter(const uint32_t*, racelogic::Round*) { return false; }
bool race::roundEnded(uint32_t, racelogic::Round*) { return false; }

int main() {
    laplog::begin();
    boot = laplog::newStart();
    const auto run = [] {
        for (int i = 0; i < 3; ++i, nowUs += 100000) {   // one write or erase in each
            laplog::quiet().step((uint32_t)(nowUs / 1000), false, true);
            laplog::poll();
        }
    };
    run();
    CHECK(laplog::works() && !laplog::saved().waiting && !laplog::saved().lost && !laplog::newest());
    gate::Station link(gate::kDefaultNet, boot);
    station = &link;
    uint32_t wrong = 0;   // the first
    for (uint32_t k = 1; k <= kPasses; ++k) {
        link.addPass((uint8_t)(k % 8), k, 900, 5658);
        run();
        laps::Place at = 0;
        laps::Record r;
        const bool good = laplog::before(&at, &r) > 0 && r.kind == laps::Kind::Pass && r.ms == k && r.number == (uint16_t)k;
        if (!wrong && (!good || laplog::saved().waiting || laplog::saved().lost)) wrong = k;
    }
    CHECK(!wrong);
    if (wrong) printf("  pass %u is not saved at once\n", (unsigned)wrong);
    printf("test_lap_log: %d checks, %d failed, %u passes\n", checks, fails, kPasses);
    return fails ? 1 : 0;
}
