// What src/power.cpp, saving.cpp and rest.cpp use of ESP-IDF, for
// test_power_faults.cpp, which has the charger, the clock and the storage.
// run.sh makes every ESP-IDF header they include this one.
#pragma once

#include "esp_idf_stub.h"
#include "nvs_stub.h"

#undef ESP_LOGE
#undef ESP_LOGW
void said(char level, const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));
#define ESP_LOGE(tag, ...) do { said('E', tag, __VA_ARGS__); } while (0)
#define ESP_LOGW(tag, ...) do { said('W', tag, __VA_ARGS__); } while (0)
// What a restart leaves: the test keeps the section from one start to the next.
#define RTC_NOINIT_ATTR __attribute__((section("rtc_kept")))

typedef struct Charger *i2c_master_dev_handle_t, *i2c_master_bus_handle_t;
struct i2c_master_bus_config_t {
    int i2c_port;
    gpio_num_t sda_io_num, scl_io_num;
    int clk_source, glitch_ignore_cnt;
};
struct i2c_device_config_t { int dev_addr_length, device_address, scl_speed_hz; };
#define I2C_NUM_0 0
#define I2C_CLK_SRC_DEFAULT 0
#define I2C_ADDR_BIT_LEN_7 0
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t*, i2c_master_bus_handle_t* bus);
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t, const i2c_device_config_t*, i2c_master_dev_handle_t* dev);
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t, const uint8_t* data, size_t n, int ms);
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t, const uint8_t* out, size_t n, uint8_t* in, size_t m, int ms);

typedef void *temperature_sensor_handle_t, *adc_oneshot_unit_handle_t, *adc_cali_handle_t;
struct temperature_sensor_config_t { int from, to; };
#define TEMPERATURE_SENSOR_CONFIG_DEFAULT(a, b) {a, b}
esp_err_t temperature_sensor_install(const temperature_sensor_config_t*, temperature_sensor_handle_t* h);
inline esp_err_t temperature_sensor_enable(temperature_sensor_handle_t) { return ESP_OK; }
esp_err_t temperature_sensor_get_celsius(temperature_sensor_handle_t, float* c);

struct adc_oneshot_unit_init_cfg_t { int unit_id; };
struct adc_oneshot_chan_cfg_t { int atten, bitwidth; };
#define ADC_UNIT_1 0
#define ADC_CHANNEL_0 0
#define ADC_ATTEN_DB_12 0
#define ADC_BITWIDTH_12 0
inline esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t*, adc_oneshot_unit_handle_t* h) { return *h = (void*)1, ESP_OK; }
inline esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t, int, const adc_oneshot_chan_cfg_t*) { return ESP_OK; }
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t, int, int* raw);
inline esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t, int raw, int* mv) { return *mv = raw, ESP_OK; }
