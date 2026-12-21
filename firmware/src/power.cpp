// BQ25895 charger and PoE input sense. From the board test firmware
// (test-firmware/src/power.cpp at commit 2b05d58): the cells have no protection board, so the
// firmware sets the charge limits and disconnects the battery when it runs low
// (power_logic.h, with the readings as data). poll() runs every 2 s in the
// peripheral task (periph.cpp), and makes every change to the charger: the
// charge settings saved from the page or the base station, and turning off.
// Turning off is the same ship mode as the cut-off, after the charger's delay
// of 10-15 s so the answer still goes out; plugging in power turns it on.
#include "power.h"

#include <stdio.h>

#include "board.h"
#include "driver/i2c_master.h"
#include "driver/temperature_sensor.h"
#include "esp_attr.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "power_logic.h"

namespace power {
namespace {

const char* kTag = "power";
constexpr uint8_t kAddress = 0x6A;

i2c_master_dev_handle_t charger;
adc_oneshot_unit_handle_t adc;
adc_cali_handle_t cali;
SemaphoreHandle_t lock;   // the last reading and the settings: peripheral task, web server and LoRa
SemaphoreHandle_t bus;    // one transfer with the charger: no light sleep in the middle of one (rest.cpp)

constexpr uint8_t kStoredVersion = 1;
struct Stored {
    uint8_t version;
    hw::PowerSettings settings;
};
hw::PowerSettings settings;   // in force; saved by poll() when unsaved
bool unsaved = false;
bool offAsked = false;        // turnOff(): poll() starts ship mode
bool batfetOff = false;       // REG09 BATFET_DIS as last read
temperature_sensor_handle_t thermometer;
hw::Opt<float> tempC;         // the last reading
powerlogic::TempGuard tempGuard;
bool cold = false, hot = false;

// Whether a battery was seen fitted, kept over restarts (an update) but not
// over power loss: a full battery on outside power looks like none.
constexpr uint32_t kSeenMagic = 0xBA77E21E;
RTC_NOINIT_ATTR uint32_t batterySeen;
// The cut-off's count of low readings, kept over restarts the same way
// (the magic in the high bits, the count in the low byte).
constexpr uint32_t kLowMagic = 0x10CB7E00;
RTC_NOINIT_ATTR uint32_t lowReadings;

// Last reading, for the status page and /api/hw.
struct Reading {
    bool valid = false;
    powerlogic::Registers regs;
    int poeMv = -1;   // -1: the sense does not work
} last;
powerlogic::LowBatteryGuard guard;
powerlogic::BatteryGauge gauge;   // poll() only
int gaugePct = -1;                // its last answer, under lock

bool read(uint8_t reg, uint8_t* value) {
    if (!charger) return false;
    xSemaphoreTake(bus, portMAX_DELAY);
    const bool ok = i2c_master_transmit_receive(charger, &reg, 1, value, 1, 50) == ESP_OK;
    xSemaphoreGive(bus);
    return ok;
}

bool write(uint8_t reg, uint8_t value) {
    if (!charger) return false;
    const uint8_t data[2] = {reg, value};
    xSemaphoreTake(bus, portMAX_DELAY);
    const bool ok = i2c_master_transmit(charger, data, 2, 50) == ESP_OK;
    xSemaphoreGive(bus);
    return ok;
}

bool update(uint8_t reg, uint8_t mask, uint8_t bits) {
    uint8_t v;
    return read(reg, &v) && write(reg, (uint8_t)((v & ~mask) | bits));
}

bool lastOnBattery = false;   // the last reading said so; poll() only
bool oneShotStuck = false;    // a one-shot conversion did not finish: continuous from then on

// On battery, one conversion per poll (CONV_START), read at the next poll
// (it takes about 1 s): the charger's REGN and the TS divider stay off in
// between (docs/hardware-review.md, item 5). Else continuous (CONV_RATE):
// one-shot conversions never finish with no battery fitted (test firmware,
// December 2026). One that has not finished by the next poll means
// continuous for good, so the cut-off never reads stale values.
void startAdc(bool onBattery) {
    uint8_t reg02 = 0;
    if (onBattery && !oneShotStuck && read(0x02, &reg02) && (reg02 & 0xC0) == 0x80) {
        oneShotStuck = true;
        ESP_LOGE(kTag, "battery reading did not finish within a poll: reading continuously");
    }
    if (onBattery && !oneShotStuck) update(0x02, 0xC0, 0x80);   // CONV_START, CONV_RATE 0
    else update(0x02, 0x40, 0x40);
}

// No I2C watchdog, the charge settings, 500 mA input limit unless PoE is
// there (USB from a computer shares the charger's input), and on battery no
// 5 V boost: it feeds only PMID, which nothing on this board uses
// (docs/hardware-review.md, item 1). Re-applied because plugging in power
// resets some of them.
void applyLimits(int poeMv, const hw::PowerSettings& s, bool heldOff) {
    const bool poe = poeMv >= powerlogic::kPoePresentMv;
    const bool onBattery = lastOnBattery && !poe;
    update(0x07, 0x30, 0x00);
    update(0x04, 0x7F, powerlogic::chargeCode(s));
    update(0x06, 0xFC, powerlogic::fullCode(s));
    // OTG_CONFIG, CHG_CONFIG
    update(0x03, 0x30, (uint8_t)((onBattery ? 0x00 : 0x20) | (s.charge && !heldOff ? 0x10 : 0x00)));
    int inputMa = poe ? 1300 : 500;
    update(0x00, 0x3F, (uint8_t)((inputMa - 100) / 50));
    startAdc(onBattery);
}

// The latest ADC results; false before the first conversion. (On PoE the
// system voltage alone reads 0 on this board: seen in the test firmware too.
// Not understood yet; shown as read.)
bool measure(powerlogic::Registers& r) {
    return read(0x0B, &r.status) && read(0x0C, &r.faults) && read(0x0E, &r.bat) && read(0x0F, &r.sys) &&
           read(0x10, &r.ts) && read(0x11, &r.bus) && read(0x12, &r.charge) && powerlogic::converted(r);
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

hw::PowerSettings load() {
    hw::PowerSettings s;
    nvs_handle_t h;
    if (nvs_flash_init() != ESP_OK || nvs_open("c5ui", NVS_READONLY, &h) != ESP_OK) return s;
    Stored stored;
    size_t size = sizeof stored;
    if (nvs_get_blob(h, "power", &stored, &size) == ESP_OK && size == sizeof stored && stored.version == kStoredVersion &&
        powerlogic::valid(stored.settings))
        s = stored.settings;
    nvs_close(h);
    return s;
}

bool save(const hw::PowerSettings& s) {
    nvs_handle_t h;
    if (nvs_open("c5ui", NVS_READWRITE, &h) != ESP_OK) return false;
    Stored stored = {kStoredVersion, s};
    bool ok = nvs_set_blob(h, "power", &stored, sizeof stored) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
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
    xSemaphoreTake(lock, portMAX_DELAY);
    hw::PowerSettings s = settings;
    bool toSave = unsaved, off = offAsked;
    offAsked = false;
    xSemaphoreGive(lock);
    hw::Opt<float> t;
    float celsius = 0;
    if (thermometer && temperature_sensor_get_celsius(thermometer, &celsius) == ESP_OK) t.set(celsius);
    tempGuard.sample(t);
    const bool tooCold = tempGuard.cold(), tooHot = tempGuard.hot();
    if (tooCold != cold || tooHot != hot)
        ESP_LOGW(kTag, "timer at %.1f C: charging %s", (double)celsius,
                 tooCold ? "held off (cold)" : tooHot ? "held off (hot)" : "allowed again");
    applyLimits(poe, s, tooCold || tooHot);
    if (toSave) {
        if (save(s)) {
            ESP_LOGW(kTag, "charging %s, %u mA, to %u mV: saved", s.charge ? "on" : "off", s.maxMa, s.fullMv);
            xSemaphoreTake(lock, portMAX_DELAY);
            if (settings.charge == s.charge && settings.maxMa == s.maxMa && settings.fullMv == s.fullMv) unsaved = false;
            xSemaphoreGive(lock);
        } else {
            ESP_LOGE(kTag, "charge settings in force but NOT saved; trying again");
        }
    }
    powerlogic::Registers r;
    bool ok = measure(r);
    uint8_t reg09 = 0;
    bool haveReg09 = read(0x09, &reg09);
    bool onBattery = ok && powerlogic::onBattery(r.status);
    lastOnBattery = onBattery;
    bool fetOff = haveReg09 && (reg09 & 0x20);
    // The power source and any charger fault into the log as they change.
    // REG0C latches a fault until read, and measure() reads it once a poll.
    static uint8_t loggedStatus = 0xFF, loggedFaults = 0;
    if (ok && ((r.status >> 5) != (loggedStatus >> 5) || r.faults != loggedFaults)) {
        uint8_t reg03 = 0;
        bool have03 = read(0x03, &reg03);
        char reg03Text[32] = "REG03 unread";   // "REG03 0xFF (OTG_CONFIG 1)" and its end
        if (have03) snprintf(reg03Text, sizeof reg03Text, "REG03 0x%02X (OTG_CONFIG %d)", reg03, (reg03 >> 5) & 1);
        ESP_LOGW(kTag, "VBUS_STAT %u (%s), VBUS %d mV, battery %d mV, %s, faults 0x%02X", r.status >> 5,
                 onBattery ? "battery" : "outside power", powerlogic::busMv(r.bus), powerlogic::batteryMv(r.bat),
                 reg03Text, r.faults);
        loggedStatus = r.status;
        loggedFaults = r.faults;
    }
    // On outside power the battery belongs connected: a turn-off asked for
    // just before power came back would otherwise leave it cut off, never
    // charged, until power is plugged in again.
    if (ok && !onBattery && fetOff && update(0x09, 0x20, 0x00)) {
        ESP_LOGW(kTag, "outside power: battery connected again");
        fetOff = false;
    }
    if (off) {
        if (onBattery && update(0x09, 0x28, 0x28)) {   // BATFET_DLY, BATFET_DIS
            ESP_LOGW(kTag, "turning off in 10-15 s (ship mode). Plug in power to turn on.");
            fetOff = true;
        } else {
            ESP_LOGE(kTag, "turn-off refused: %s", onBattery ? "the charger did not take it" : "not on battery");
        }
    }
    int pct = -1;
    if (ok) {
        powerlogic::Battery b = powerlogic::battery(r);
        if (b == powerlogic::Battery::Fitted) batterySeen = kSeenMagic;
        if (b == powerlogic::Battery::Missing) batterySeen = 0;
        const int mv = powerlogic::batteryMv(r.bat);
        pct = gauge.sample(mv, powerlogic::charge(r.status), powerlogic::chargeMa(r.charge), powerlogic::kBaseLoadMa, s,
                           onBattery);
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    gaugePct = pct;
    last.poeMv = poe;
    last.valid = ok;
    if (ok) last.regs = r;
    batfetOff = fetOff;
    tempC = t;
    cold = tooCold;
    hot = tooHot;
    xSemaphoreGive(lock);
    if (!ok) return;
    int mv = powerlogic::batteryMv(r.bat);
    bool flat = guard.sample(onBattery, mv);
    lowReadings = kLowMagic | (uint32_t)guard.count();
    if (flat) {
        ESP_LOGE(kTag, "battery at %d mV: disconnecting it (ship mode). Plug in power to wake.", mv);
        update(0x09, 0x28, 0x20);   // BATFET off at once
    }
}

hw::PowerSettings getSettings() {
    if (!lock) return hw::PowerSettings();
    xSemaphoreTake(lock, portMAX_DELAY);
    hw::PowerSettings s = settings;
    xSemaphoreGive(lock);
    return s;
}

bool setSettings(const hw::PowerSettings& asked) {
    hw::PowerSettings s = powerlogic::stepped(asked);
    if (!lock || !powerlogic::valid(s)) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    settings = s;
    unsaved = true;
    xSemaphoreGive(lock);
    return true;
}

bool turnOff() {
    if (!lock) return false;
    hw::Power p;
    snapshot(p);
    if (p.source != hw::Source::Battery) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    offAsked = true;
    xSemaphoreGive(lock);
    return true;
}

bool batteryOnly() {
    hw::Power p;
    snapshot(p);
    bool poe = p.poeMv.known && p.poeMv.value >= powerlogic::kPoePresentMv;
    return p.source == hw::Source::Battery && !poe;
}

void snapshot(hw::Power& out) {
    if (!lock) {
        out = hw::Power();
        return;
    }
    powerlogic::Context c;
    xSemaphoreTake(lock, portMAX_DELAY);
    Reading r = last;
    c.settings = settings;
    c.turningOff = offAsked || batfetOff;
    c.tempC = tempC;
    c.cold = cold;
    c.hot = hot;
    c.batterySeen = batterySeen == kSeenMagic;
    if (gaugePct >= 0) c.batPct.set(gaugePct);
    xSemaphoreGive(lock);
    powerlogic::describe(r.valid ? &r.regs : nullptr, r.poeMv, c, out);
}

void begin() {
    settings = load();   // before the lock exists: nothing else runs yet
    if ((lowReadings & 0xFFFFFF00) == kLowMagic) guard = powerlogic::LowBatteryGuard((int)(lowReadings & 0xFF));
    lock = xSemaphoreCreateMutex();
    bus = xSemaphoreCreateMutex();
    if (!lock || !bus) {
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
    // The chip's own thermometer, for the temperature guard (-10 to 80 C).
    temperature_sensor_config_t tc = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&tc, &thermometer) != ESP_OK || temperature_sensor_enable(thermometer) != ESP_OK) {
        thermometer = nullptr;
        ESP_LOGE(kTag, "no temperature sensor: charging is NOT held off in the cold or heat");
    }
    // Limits now, not at the first poll: the cells may be charging already.
    // Not charging until the first temperature reading.
    applyLimits(poeMillivolts(), settings, thermometer != nullptr);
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
        static const char* const kBattery[] = {" (full, or no battery fitted)", " (no battery fitted)", ""};
        n = snprintf(out, cap,
                     "Power: PoE %.1f V; charger input %d mV (%s), system %d mV, battery %d mV%s, %s %d mA, faults 0x%02X, "
                     "TS %.1f %%\n",
                     poe, powerlogic::busMv(g.bus), kSource[g.status >> 5], powerlogic::systemMv(g.sys),
                     powerlogic::batteryMv(g.bat), kBattery[(int)powerlogic::battery(g)], kCharge[(g.status >> 3) & 3],
                     powerlogic::chargeMa(g.charge), g.faults, (double)powerlogic::tsPct(g.ts));
    }
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

bool holdForNap(int waitMs) {
    return !charger || xSemaphoreTake(bus, pdMS_TO_TICKS(waitMs)) == pdTRUE;
}

void endNap() {
    if (charger) xSemaphoreGive(bus);
}

}  // namespace power
