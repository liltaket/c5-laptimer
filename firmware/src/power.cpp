// BQ25895 charger and PoE input sense. From the board test firmware
// (test-firmware/src/power.cpp at commit 2b05d58): the cells have no protection board, so the
// firmware sets the charge limits and disconnects the battery when it runs low
// (power_logic.h, with the readings as data). poll() runs every 2 s in the
// peripheral task (periph.cpp).
#include "power.h"

#include <stdio.h>

#include "board.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "power_logic.h"

namespace power {
namespace {

const char* kTag = "power";
constexpr uint8_t kAddress = 0x6A;

i2c_master_dev_handle_t charger;
adc_oneshot_unit_handle_t adc;
adc_cali_handle_t cali;
SemaphoreHandle_t lock;   // the last reading: peripheral task and web server

// Last reading, for the status page and /api/hw.
struct Reading {
    bool valid = false;
    powerlogic::Registers regs;
    int poeMv = -1;   // -1: the sense does not work
} last;
powerlogic::LowBatteryGuard guard;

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
void applyLimits(int poeMv) {
    update(0x07, 0x30, 0x00);
    update(0x04, 0x7F, 1024 / 64);
    int inputMa = poeMv >= powerlogic::kPoePresentMv ? 1300 : 500;
    update(0x00, 0x3F, (uint8_t)((inputMa - 100) / 50));
    startAdc();
}

// The latest ADC results; false before the first conversion. (On PoE the
// system voltage alone reads 0 on this board: seen in the test firmware too.
// Not understood yet; shown as read.)
bool measure(powerlogic::Registers& r) {
    return read(0x0B, &r.status) && read(0x0C, &r.faults) && read(0x0E, &r.bat) && read(0x0F, &r.sys) &&
           read(0x11, &r.bus) && read(0x12, &r.charge) && powerlogic::converted(r);
}

int poeMillivolts() {
    float v = poeVolts();
    return v < 0 ? -1 : (int)(v * 1000.0f + 0.5f);
}

Reading copy() {
    xSemaphoreTake(lock, portMAX_DELAY);
    Reading r = last;
    xSemaphoreGive(lock);
    return r;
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

void poll() {
    if (!lock) return;
    int poe = poeMillivolts();
    applyLimits(poe);
    powerlogic::Registers r;
    bool ok = measure(r);
    xSemaphoreTake(lock, portMAX_DELAY);
    last.poeMv = poe;
    last.valid = ok;
    if (ok) last.regs = r;
    xSemaphoreGive(lock);
    if (!ok) return;
    int mv = powerlogic::batteryMv(r.bat);
    if (guard.sample(powerlogic::onBattery(r.status), mv)) {
        ESP_LOGE(kTag, "battery at %d mV: disconnecting it (ship mode). Plug in power to wake.", mv);
        update(0x09, 0x20, 0x20);   // BATFET off
    }
}

void snapshot(hw::Power& out) {
    if (!lock) {
        out = hw::Power();
        return;
    }
    Reading r = copy();
    powerlogic::describe(r.valid ? &r.regs : nullptr, r.poeMv, out);
}

bool lowBattery() {
    hw::Power p;
    snapshot(p);
    return p.low;
}

void begin() {
    lock = xSemaphoreCreateMutex();
    if (!lock) {
        ESP_LOGE(kTag, "no memory: charger limits and battery guard NOT running");
        return;
    }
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
    // Limits now, not at the first poll: the cells may be charging already.
    applyLimits(poeMillivolts());
}

size_t describe(char* out, size_t cap) {
    if (!cap) return 0;
    static const char* const kSource[] = {"none", "USB", "USB CDP", "charger", "HV", "unknown", "adapter", "battery boost"};
    static const char* const kCharge[] = {"not charging", "pre-charge", "charging", "full"};
    Reading r = lock ? copy() : Reading();
    float poe = r.poeMv / 1000.0f;
    int n;
    if (!lock) {
        n = snprintf(out, cap, "Power: not running (see /log)\n");
    } else if (!r.valid) {
        n = snprintf(out, cap, "Power: PoE %.1f V, charger: no reading yet\n", poe);
    } else {
        const powerlogic::Registers& g = r.regs;
        bool battery = powerlogic::batteryPresent(g);
        n = snprintf(out, cap,
                     "Power: PoE %.1f V; charger input %d mV (%s), system %d mV, battery %d mV%s, %s %d mA, faults 0x%02X\n",
                     poe, powerlogic::busMv(g.bus), kSource[g.status >> 5], powerlogic::systemMv(g.sys),
                     powerlogic::batteryMv(g.bat), battery ? "" : " (no battery fitted, or full)",
                     kCharge[(g.status >> 3) & 3], powerlogic::chargeMa(g.charge), g.faults);
    }
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace power
