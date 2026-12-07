// BQ25895 charger on I2C, and the PoE input voltage on the ADC.
#include <stdio.h>

#include "app.h"
#include "board.h"
#include "driver/i2c_master.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "logic.h"

namespace power {
namespace {

constexpr uint8_t kAddress = 0x6A;
constexpr float kPoePresentVolts = 30.0f;

i2c_master_dev_handle_t charger;
adc_oneshot_unit_handle_t adc;
adc_cali_handle_t cali;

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

// Conservative settings, re-applied because plugging in power resets some:
// no I2C watchdog, 1024 mA charge current, and 500 mA input limit unless
// PoE is there (USB from a computer shares the charger's input).
void applyLimits() {
    update(0x07, 0x30, 0x00);
    update(0x04, 0x7F, 1024 / 64);
    int inputMa = poeVolts() > kPoePresentVolts ? 1300 : 500;
    update(0x00, 0x3F, (uint8_t)((inputMa - 100) / 50));
}

bool measure(int* batteryMv, int* systemMv, int* busMv, int* chargeMa) {
    if (!update(0x02, 0xC0, 0x80)) return false;   // one ADC conversion
    uint8_t v = 0x80;
    for (int i = 0; i < 150 && (v & 0x80); ++i) {
        app::sleepMs(10);
        if (!read(0x02, &v)) return false;
    }
    uint8_t b, s, u, c;
    if ((v & 0x80) || !read(0x0E, &b) || !read(0x0F, &s) || !read(0x11, &u) || !read(0x12, &c)) return false;
    *batteryMv = logic::bqBatteryMv(b);
    *systemMv = logic::bqSystemMv(s);
    *busMv = logic::bqBusMv(u);
    *chargeMa = logic::bqChargeMa(c);
    return true;
}

void guardTask(void*) {
    logic::LowBatteryGuard guard;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        applyLimits();
        uint8_t status;
        int bat, sys, bus, ichg;
        if (!read(0x0B, &status) || !measure(&bat, &sys, &bus, &ichg)) continue;
        int source = status >> 5;
        bool onBattery = source == 0 || source == 7;
        if (guard.sample(onBattery, bat)) {
            printf("\nBattery at %d mV: disconnecting it (ship mode). Plug in power to wake.\n", bat);
            buzzer::beep(800, 800);
            update(0x09, 0x20, 0x20);   // BATFET off
        }
    }
}

}  // namespace

float poeVolts() {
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
    adc_oneshot_unit_init_cfg_t unit = {};
    unit.unit_id = ADC_UNIT_1;
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit, &adc));
    adc_oneshot_chan_cfg_t ch = {};
    ch.atten = ADC_ATTEN_DB_12;
    ch.bitwidth = ADC_BITWIDTH_12;
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, ADC_CHANNEL_0, &ch));
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cc = {};
    cc.unit_id = ADC_UNIT_1;
    cc.chan = ADC_CHANNEL_0;
    cc.atten = ADC_ATTEN_DB_12;
    cc.bitwidth = ADC_BITWIDTH_12;
    if (adc_cali_create_scheme_curve_fitting(&cc, &cali) != ESP_OK) cali = nullptr;
#endif

    i2c_master_bus_config_t bus = {};
    bus.i2c_port = I2C_NUM_0;
    bus.sda_io_num = (gpio_num_t)board::kI2cSda;
    bus.scl_io_num = (gpio_num_t)board::kI2cScl;
    bus.clk_source = I2C_CLK_SRC_DEFAULT;
    bus.glitch_ignore_cnt = 7;
    i2c_master_bus_handle_t handle;
    if (i2c_new_master_bus(&bus, &handle) != ESP_OK) return;
    i2c_device_config_t dev = {};
    dev.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev.device_address = kAddress;
    dev.scl_speed_hz = 100000;
    if (i2c_master_bus_add_device(handle, &dev, &charger) != ESP_OK) charger = nullptr;
    applyLimits();
    xTaskCreate(guardTask, "battery", 4096, nullptr, 3, nullptr);
}

void testCharger() {
    uint8_t id, status, faults;
    if (!read(0x14, &id)) {
        app::report(app::kCharger, app::Status::Fail, "no answer at I2C address 0x6A");
        return;
    }
    if (((id >> 3) & 7) != 7) {
        app::report(app::kCharger, app::Status::Fail, "wrong part number, REG14=0x%02X", id);
        return;
    }
    read(0x0C, &faults);   // the first read returns latched faults
    int bat, sys, bus, ichg;
    if (!read(0x0C, &faults) || !read(0x0B, &status) || !measure(&bat, &sys, &bus, &ichg)) {
        app::report(app::kCharger, app::Status::Fail, "I2C reads failed");
        return;
    }
    static const char* const kSource[] = {"none", "USB", "USB CDP", "charger", "HV", "unknown", "adapter", "battery boost"};
    static const char* const kCharge[] = {"not charging", "pre-charge", "charging", "full"};
    bool noBattery = bat < 2500;
    app::Status result = faults ? app::Status::Warn : app::Status::Pass;
    if (noBattery || bat < 3400) result = app::Status::Warn;
    app::report(app::kCharger, result,
                "BQ25895, battery %d mV%s, system %d mV, input %d mV (%s), %s %d mA, faults 0x%02X", bat,
                noBattery ? " (none fitted?)" : (bat < 3400 ? " (LOW)" : ""), sys, bus, kSource[status >> 5],
                kCharge[(status >> 3) & 3], ichg, faults);
}

void testPower() {
    float v = poeVolts();
    if (v < 0) {
        app::report(app::kPower, app::Status::Fail, "ADC read failed");
    } else if (v > kPoePresentVolts) {
        app::report(app::kPower, v < 58 ? app::Status::Pass : app::Status::Warn, "PoE input %.1f V", v);
    } else if (v < 3) {
        app::report(app::kPower, app::Status::Warn, "no PoE (sense %.1f V). Test it with USB unplugged", v);
    } else {
        app::report(app::kPower, app::Status::Fail, "unexpected PoE sense voltage %.1f V", v);
    }
}

}  // namespace power
