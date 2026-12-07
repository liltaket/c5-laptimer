// WS2812B chain (RMT) and the buzzer (LEDC).
#include <string.h>

#include "app.h"
#include "board.h"
#include "driver/ledc.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_rom_sys.h"

namespace leds {
namespace {
rmt_channel_handle_t channel;
rmt_encoder_handle_t encoder;
uint8_t pixels[board::kLedCount * 3];   // GRB
// 17 LEDs at full white would be about 1 A, so every value is scaled down.
constexpr int kMaxLevel = 48;
}  // namespace

void begin() {
    rmt_tx_channel_config_t tx = {};
    tx.gpio_num = (gpio_num_t)board::kLedData;
    tx.clk_src = RMT_CLK_SRC_DEFAULT;
    tx.resolution_hz = 10 * 1000 * 1000;
    tx.mem_block_symbols = 48;
    tx.trans_queue_depth = 1;
    ESP_ERROR_CHECK(rmt_new_tx_channel(&tx, &channel));
    rmt_bytes_encoder_config_t bytes = {};
    bytes.bit0.level0 = 1;
    bytes.bit0.duration0 = 3;
    bytes.bit0.level1 = 0;
    bytes.bit0.duration1 = 9;
    bytes.bit1.level0 = 1;
    bytes.bit1.duration0 = 8;
    bytes.bit1.level1 = 0;
    bytes.bit1.duration1 = 5;
    bytes.flags.msb_first = 1;
    ESP_ERROR_CHECK(rmt_new_bytes_encoder(&bytes, &encoder));
    ESP_ERROR_CHECK(rmt_enable(channel));
    fill(0, 0, 0);
    show();
}

void set(int i, uint8_t r, uint8_t g, uint8_t b) {
    if (i < 0 || i >= board::kLedCount) return;
    pixels[3 * i] = (uint8_t)(g * kMaxLevel / 255);
    pixels[3 * i + 1] = (uint8_t)(r * kMaxLevel / 255);
    pixels[3 * i + 2] = (uint8_t)(b * kMaxLevel / 255);
}

void fill(uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 0; i < board::kLedCount; ++i) set(i, r, g, b);
}

void show() {
    rmt_transmit_config_t cfg = {};
    if (rmt_transmit(channel, encoder, pixels, sizeof pixels, &cfg) == ESP_OK) rmt_tx_wait_all_done(channel, 100);
    esp_rom_delay_us(300);   // latch
}

}  // namespace leds

namespace buzzer {

void begin() {
    ledc_timer_config_t timer = {};
    timer.speed_mode = LEDC_LOW_SPEED_MODE;
    timer.duty_resolution = LEDC_TIMER_10_BIT;
    timer.timer_num = LEDC_TIMER_0;
    timer.freq_hz = 2700;
    timer.clk_cfg = LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    ledc_channel_config_t ch = {};
    ch.gpio_num = board::kBuzzer;
    ch.speed_mode = LEDC_LOW_SPEED_MODE;
    ch.channel = LEDC_CHANNEL_0;
    ch.timer_sel = LEDC_TIMER_0;
    ch.duty = 0;
    ESP_ERROR_CHECK(ledc_channel_config(&ch));
}

void beep(int hz, int ms) {
    ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, hz);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 512);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    app::sleepMs(ms);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

}  // namespace buzzer
