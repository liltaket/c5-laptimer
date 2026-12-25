// C5 lap timer firmware: the boot order and the scan loop.
//
// The 5.8 GHz receiver (radio.cpp, dump.cpp, meter.cpp) is FPVGate C5MK's,
// by way of liltaket/esp32-c5-laprf-timer (CC BY-NC-SA 4.0, see the
// repository README). For each enabled LapRF seat the scan retunes the LO
// 10 MHz below the seat's frequency (PLL only), takes one short I/Q dump and
// measures the band power around it (scan_core.h). Receive only.
#include "c5lt.h"
#include "lap_log.h"
#include "laprf_tcp.h"
#include "dump.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/uart_ll.h"
#include "lora.h"
#include "meter.h"
#include "mode_log.h"
#include "ota_esp.h"
#include "pair_esp.h"
#include "periph.h"
#include "race.h"
#include "radio.h"
#include "saving.h"
#include "scan_core.h"
#include "storage.h"
#include "sdkconfig.h"
#include "timing.h"

namespace {

const char* kTag = "radio";
constexpr int kOffsetMhz = mp::kOffsetHz / 1000000;   // the seat's frequency sits this far above the LO
constexpr int kBwMode = 1;           // wide analog bandwidth
constexpr int kCheckSamples = 2048;  // the boot check's dumps
constexpr int kScanSamples = 256;    // the scan's dumps
constexpr int kHopSkip = 3;          // radio::hopNoWait: no 5G clock or frequency-memory update
constexpr dump::Mode kScanDump = dump::Mode::Direct;

// The scan's meter, in main SRAM (faster than LP RAM).
mp::BandMeter scanMeter;

// Whether a dump shows noise from the receiver, at the scan's gain. Without
// a label nothing is logged.
bool dumpLooksLive(const char* label, const mp::BandMeter& meter) {
    mp::MeterResult r;
    int64_t t;
    bool fb;
    radio::forceGain(scan::kDefaultGain);
    radio::hop(5658 - kOffsetMhz);   // Raceband R1
    esp_rom_delay_us(2000);
    bool ok = dump::capture(meter.samples(), dump::Mode::Stock, &t, &fb);
    if (ok) meter.measure(dump::words(), scan::kDefaultGain, r);
    bool live = ok && r.db > -20 && r.gainMismatch == 0;
    if (label) ESP_LOGW(kTag, "%s: complete=%d db=%.2f dc=%.2f/%.2f gainfield=%d (bad %d) -> %s", label, ok, ok ? r.db : 0.0f,
             r.dcI, r.dcQ, ok ? mp::wordGain(dump::words()[0]) : -1, r.gainMismatch, live ? "live" : "NOT live");
    return live;
}

// The radio along the scan's path: hopNoWait (the PLL has settled when it
// returns, so no settle delay) and a short capture measured in one pass.
class ScanRadio : public scan::RadioPort {
public:
    void hop(int mhz, int gain) override {
        radio::hopNoWait(mhz - kOffsetMhz, nullptr, kHopSkip);
        // Always: forceGain only writes if the lock has gone, and the cached
        // index can't tell whether it has.
        radio::forceGain(gain);
    }
    bool measure(float* db, uint32_t* tUs) override {
        int64_t t = esp_timer_get_time();
        bool fellBack;
        bool ok = dump::capture(scanMeter.samples(), kScanDump, &t, &fellBack);
        *tUs = (uint32_t)t;
        // The dump is complete and nothing writes the bank until the next.
        if (ok) *db = scanMeter.power((const uint32_t*)dump::words());
        return ok;
    }
    bool check() override {
        // Without Wi-Fi or the meter's memory only a restart helps.
        if (!usable) return false;
        // The scan's own meter: the boot check's is gone. Not
        // logged: it runs every few seconds while the fault lasts.
        if (dumpLooksLive(nullptr, scanMeter) && dump::seed(kCheckSamples)) return true;
        radio::txOff();
        radio::rxOn();
        return dumpLooksLive(nullptr, scanMeter) && dump::seed(kCheckSamples);
    }
    int gainMax() override { return radio::gainMax(); }
    bool usable = false;   // Wi-Fi is up and the meter has its memory
};
ScanRadio scanRadio;

// ---- boot check: are dumps live without the extra RX-on calls? ------------

// Returns false if the radio didn't come up (no Wi-Fi, no meter memory or no
// live dumps).
bool bringUp() {
    // The check's meter only lives through the check, in LP RAM when it has
    // room.
    mp::BandMeter check(true);
    const bool meters = check.configure(kCheckSamples) && scanMeter.configure(kScanSamples);
    if (!meters) ESP_LOGE(kTag, "no memory for the meters");
    bool wifi = radio::begin(kBwMode);
    ESP_LOGW(kTag, "wifi=%d gainmax=%d xtalsel=%u trim=%d", wifi, radio::gainMax(), radio::xtalSel(),
             radio::freqTrim());
    scanRadio.usable = meters && wifi;
    // First without any extra calls, then with TX forced off (kept as a
    // safety measure), and only if still flat, with the RX-on calls.
    dumpLooksLive("plain", check);
    radio::txOff();
    bool live = dumpLooksLive("txoff", check);
    if (!live) {
        radio::rxOn();
        live = dumpLooksLive("rxon", check);
    }
    return dump::seed(kCheckSamples) && meters && wifi && live;
}

// ---- sharing the CPU (c5lt.h, task priorities) ---------------------------

TaskHandle_t scanTask;
esp_timer_handle_t lendTimer;

void endLend(void*) { vTaskPrioritySet(scanTask, c5lt::kScanPriority); }

// Between two scan cycles, once per kScanSliceUs: the tasks below the scan
// that are ready run now, for kLendUs at most. With none ready this returns
// at once.
void lendIfDue(int64_t& sliceStartUs) {
    if (esp_timer_get_time() - sliceStartUs < c5lt::kScanSliceUs) return;
    ESP_ERROR_CHECK(esp_timer_start_once(lendTimer, c5lt::kLendUs));
    vTaskPrioritySet(nullptr, c5lt::kLendPriority);   // the ready tasks above it run now
    // Back here once none of them is ready, or endLend has run.
    esp_timer_stop(lendTimer);   // fails harmlessly if it has fired
    vTaskPrioritySet(nullptr, c5lt::kScanPriority);
    esp_task_wdt_reset();   // the loop is alive and the tasks below it have had their turn
    sliceStartUs = esp_timer_get_time();
}

}  // namespace

uint16_t c5lt::bootId() {
    static const uint16_t id = laplog::newStart();
    return id;
}

extern "C" void app_main(void) {
    // Amplifier off before anything else; then the board's own parts, so the
    // board is reachable (status, log, update) even if the radio fails.
    c5lt::safePins();
    leds::dark();
    // The ROM waits for ever for UART0's clock after a reset that is not an
    // esp_restart(), such as the brownout detector's, and does not turn it on.
    // ESP-IDF turns it off at power-on, as no console uses UART0.
    uart_ll_sclk_enable(&UART0);
    c5lt::logBegin();
    auto heap = [](const char* step) {
        ESP_LOGW("boot", "%s: free %u, largest %u", step, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    };
    heap("start");
    pairesp::seedRandom();   // while nothing uses the ADC: power::begin() does
    storage::begin();   // before the modules below read their settings
    // The cells have no protection board: the charge limits and the
    // low-battery cut-off run in every mode, safe mode included.
    power::begin();
    saving::begin();   // before Ethernet and rest read the settings
    periph::start();   // peripherals: polls what has begun, safe mode too
    heap("charger");
    // Update mode (ota_esp.h): only the LoRa task besides the power guard,
    // for the memory the update needs. Before safe mode: the manifest is
    // taken as it is read, so a start that fails here is a normal one next.
    uint8_t manifest[ota::kManifestBytes];
    if (otaesp::takeManifest(manifest)) {
        c5lt::spiBus();
        if (lora::beginUpdate(manifest)) {
            heap("update mode");
            return;
        }
    }
    if (c5lt::safeMode()) {
        c5lt::spiBus();
        netname::begin();
        eth::begin();
        heap("safe mode up");
        return;
    }
    laplog::begin();   // before the start's number is asked for, and while nothing is timed
    modelog::begin();
    leds::begin();
    race::begin();
    c5lt::spiBus();
    gps::begin();
    heap("gps");
    netname::begin();
    eth::begin();
    // After Ethernet: the LoRa task starts the SX1281 at once, and started
    // while the W5500 was being set up on the same bus it sometimes got no
    // answer, or BUSY stayed high.
    lora::begin();
    heap("ethernet");
    laprftcp::begin(c5lt::kLaprfPriority);
    heap("laprf tcp");
    // The scan loop runs on in this, the main task (why: sdkconfig.defaults,
    // CONFIG_ESP_MAIN_TASK_STACK_SIZE), at the scan priority.
    static_assert(CONFIG_ESP_MAIN_TASK_STACK_SIZE >= 8192,
                  "the scan loop needs an 8 KB main task stack: delete the stale sdkconfig.<env> so "
                  "sdkconfig.defaults applies");
    vTaskPrioritySet(nullptr, c5lt::kScanPriority);
    scanTask = xTaskGetCurrentTaskHandle();
    esp_timer_create_args_t lend = {};
    lend.callback = endLend;
    lend.name = "scan_lend";
    ESP_ERROR_CHECK(esp_timer_create(&lend, &lendTimer));
    const bool radioOk = bringUp();
    timing::begin(scanRadio, radioOk);
    heap("radio");
    ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));   // fed in lendIfDue (sdkconfig.defaults)
    int64_t sliceStartUs = esp_timer_get_time();
    for (;;) {
        timing::step();
        lendIfDue(sliceStartUs);
    }
}
