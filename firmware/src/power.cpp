// BQ25895 charger and PoE input sense. From the board test firmware
// (test-firmware/src/power.cpp): the cells have no protection board, so the
// firmware sets the charge limits and disconnects the battery when it runs low.
#include <stdio.h>

#include "board.h"
#include "c5lt.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace power {
namespace {

const char* kTag = "power";
constexpr uint8_t kAddress = 0x6A;
constexpr float kPoePresentVolts = 30.0f;
constexpr int kCutoffMv = 3300;   // ten readings in a row below this on battery: ship mode

i2c_master_dev_handle_t charger;
adc_oneshot_unit_handle_t adc;
adc_cali_handle_t cali;
SemaphoreHandle_t lock;   // one I2C conversation at a time (guard task, status page)

// Last reading, for the status page.
struct Reading {
    bool valid = false;
    int batteryMv = 0, systemMv = 0, busMv = 0, chargeMa = 0;
    uint8_t status = 0, faults = 0;
} last;

bool read(uint8_t reg, uint8_t* value) {
    return charger && i2c_master_transmit_receive(charger, &reg, 1, value, 1, 50) == ESP_OK;
}

bool write(uint8_t reg, uint8_t value) {
    const uint8_t data[2] = {reg, value};
    return charger && i2c_master_transmit(charger, data, 2, 50) == ESP_OK;
}

bool update(uint8_t reg, uint8_t mask, uint8_t bits) {
    uint8_t v;
    return read(reg, &v) && write(reg, (uint8_t)((v & ~mask) | bits));
}

// Continuous ADC (CONV_RATE=1): one-shot conversions never finish with no
// battery fitted (test firmware, December 2026).
void startAdc() { update(0x02, 0x40, 0x40); }

// No I2C watchdog, 1024 mA charge current, 500 mA input limit unless PoE
// is there (USB from a computer shares the charger's input). Re-applied
// because plugging in power resets some of them.
void applyLimits() {
    update(0x07, 0x30, 0x00);
    update(0x04, 0x7F, 1024 / 64);
    int inputMa = poeVolts() > kPoePresentVolts ? 1300 : 500;
    update(0x00, 0x3F, (uint8_t)((inputMa - 100) / 50));
    startAdc();
}

// Reads the latest ADC results. All of them at zero means no conversion has
// finished yet. (On PoE the system voltage alone reads 0 on this board: seen
// in the test firmware too. Not understood yet; shown as read.)
bool measure(Reading& r) {
    uint8_t b, s, u, c;
    if (!read(0x0B, &r.status) || !read(0x0C, &r.faults) || !read(0x0E, &b) || !read(0x0F, &s) ||
        !read(0x11, &u) || !read(0x12, &c))
        return false;
    if ((b & 0x7F) == 0 && (s & 0x7F) == 0 && (u & 0x7F) == 0) return false;
    r.batteryMv = 2304 + 20 * (b & 0x7F);
    r.systemMv = 2304 + 20 * (s & 0x7F);
    r.busMv = 2600 + 100 * (u & 0x7F);
    r.chargeMa = 50 * (c & 0x7F);
    r.valid = true;
    return true;
}

void guardTask(void*) {
    int low = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        Reading r;
        xSemaphoreTake(lock, portMAX_DELAY);
        applyLimits();
        bool ok = measure(r);
        if (ok) last = r;
        xSemaphoreGive(lock);
        if (!ok) continue;
        int source = r.status >> 5;
        bool onBattery = source == 0 || source == 7;
        // Under 2.5 V: no battery fitted.
        if (!onBattery || r.batteryMv >= kCutoffMv || r.batteryMv < 2500) {
            low = 0;
        } else if (++low >= 10) {
            ESP_LOGE(kTag, "battery at %d mV: disconnecting it (ship mode). Plug in power to wake.", r.batteryMv);
            xSemaphoreTake(lock, portMAX_DELAY);
            update(0x09, 0x20, 0x20);   // BATFET off
            xSemaphoreGive(lock);
        }
    }
}

}  // namespace

float poeVolts() {
    if (!adc) return -1.0f;
    int sum = 0, n = 0;
    for (int i = 0; i < 16; ++i) {
        int raw;
        if (adc_oneshot_read(adc, ADC_CHANNEL_0, &raw) != ESP_OK) continue;
        int mv = raw * 3300 / 4095;
        if (cali) adc_cali_raw_to_voltage(cali, raw, &mv);
        sum += mv;
        ++n;
    }
    return n ? (float)sum / n / 1000.0f * board::kVinDivider : -1.0f;
}

void begin() {
    lock = xSemaphoreCreateMutex();
    adc_oneshot_unit_init_cfg_t unit = {};
    unit.unit_id = ADC_UNIT_1;
    if (adc_oneshot_new_unit(&unit, &adc) == ESP_OK) {
        adc_oneshot_chan_cfg_t ch = {};
        ch.atten = ADC_ATTEN_DB_12;
        ch.bitwidth = ADC_BITWIDTH_12;
        adc_oneshot_config_channel(adc, ADC_CHANNEL_0, &ch);
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
        adc_cali_curve_fitting_config_t cc = {};
        cc.unit_id = ADC_UNIT_1;
        cc.chan = ADC_CHANNEL_0;
        cc.atten = ADC_ATTEN_DB_12;
        cc.bitwidth = ADC_BITWIDTH_12;
        if (adc_cali_create_scheme_curve_fitting(&cc, &cali) != ESP_OK) cali = nullptr;
#endif
    } else {
        adc = nullptr;
        ESP_LOGE(kTag, "ADC1 not available: PoE sense off");
    }

    i2c_master_bus_config_t bus = {};
    bus.i2c_port = I2C_NUM_0;
    bus.sda_io_num = (gpio_num_t)board::kI2cSda;
    bus.scl_io_num = (gpio_num_t)board::kI2cScl;
    bus.clk_source = I2C_CLK_SRC_DEFAULT;
    bus.glitch_ignore_cnt = 7;
    i2c_master_bus_handle_t handle;
    if (i2c_new_master_bus(&bus, &handle) != ESP_OK) {
        ESP_LOGE(kTag, "I2C bus failed: charger limits NOT set");
        return;
    }
    i2c_device_config_t dev = {};
    dev.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev.device_address = kAddress;
    dev.scl_speed_hz = 100000;
    if (i2c_master_bus_add_device(handle, &dev, &charger) != ESP_OK) charger = nullptr;
    uint8_t id = 0;
    if (!read(0x14, &id) || ((id >> 3) & 7) != 7) ESP_LOGE(kTag, "BQ25895 not found (REG14 0x%02X)", id);
    applyLimits();
    xTaskCreate(guardTask, "battery", 3072, nullptr, c5lt::kTaskPriority, nullptr);
}

size_t describe(char* out, size_t cap) {
    if (!cap) return 0;
    static const char* const kSource[] = {"none", "USB", "USB CDP", "charger", "HV", "unknown", "adapter", "battery boost"};
    static const char* const kCharge[] = {"not charging", "pre-charge", "charging", "full"};
    Reading r = last;
    float poe = poeVolts();
    int n;
    if (!r.valid) {
        n = snprintf(out, cap, "Power: PoE %.1f V, charger: no reading yet\n", poe);
    } else {
        // With no battery the BAT pin sits near the charge voltage at 0 mA.
        bool noBattery = r.batteryMv < 2500 || (r.chargeMa == 0 && r.batteryMv >= 4000);
        n = snprintf(out, cap,
                     "Power: PoE %.1f V; charger input %d mV (%s), system %d mV, battery %d mV%s, %s %d mA, faults 0x%02X\n",
                     poe, r.busMv, kSource[r.status >> 5], r.systemMv, r.batteryMv,
                     noBattery ? " (no battery fitted, or full)" : "", kCharge[(r.status >> 3) & 3], r.chargeMa,
                     r.faults);
    }
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace power
