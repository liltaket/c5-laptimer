// The 17 WS2812B LEDs (RMT, GPIO3) and the buzzer (LEDC, GPIO12): idle colour,
// a flash in the pilot's colour on each pass, an optional beep. Settings come
// from the web page and are kept in NVS ("c5ui"/"leds").
#include <string.h>

#include "board.h"
#include "c5lt.h"
#include "driver/ledc.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace leds {
namespace {

const char* kTag = "leds";
// Full brightness on the page = this level of 255: about 200 mA for all LEDs
// white, safe on USB too (the test firmware's limit).
constexpr int kMaxLevel = 48;
constexpr uint8_t kVersion = 1;

rmt_channel_handle_t channel;
rmt_encoder_handle_t encoder;
uint8_t pixels[3 * board::kLedCount];   // GRB
QueueHandle_t events;                     // slot of each pass; 0xFF = test flash
Settings current;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
volatile bool radioFault = false;
bool beepReady = false;

void show(const uint8_t rgb[3], int percent) {
    int scale = kMaxLevel * percent / 100;
    for (int i = 0; i < board::kLedCount; ++i) {
        pixels[3 * i] = (uint8_t)(rgb[1] * scale / 255);
        pixels[3 * i + 1] = (uint8_t)(rgb[0] * scale / 255);
        pixels[3 * i + 2] = (uint8_t)(rgb[2] * scale / 255);
    }
    rmt_transmit_config_t cfg = {};
    if (rmt_transmit(channel, encoder, pixels, sizeof pixels, &cfg) == ESP_OK) rmt_tx_wait_all_done(channel, 50);
}

void tone(bool on) {
    if (!beepReady) return;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, on ? 512 : 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

Settings snapshot() {
    portENTER_CRITICAL(&lock);
    Settings s = current;
    portEXIT_CRITICAL(&lock);
    return s;
}

void task(void*) {
    static const uint8_t kRed[3] = {255, 0, 0};
    for (;;) {
        Settings s = snapshot();
        show(radioFault ? kRed : s.idle, s.brightness);
        uint8_t slot;
        if (xQueueReceive(events, &slot, pdMS_TO_TICKS(500)) != pdTRUE) continue;
        s = snapshot();
        const uint8_t* colour = slot < kPilots ? s.pilot[slot] : s.pilot[0];
        show(colour, s.brightness);
        if (s.beep) tone(true);
        vTaskDelay(pdMS_TO_TICKS(s.beep ? 120 : s.flashMs));
        tone(false);
        if (s.beep && s.flashMs > 120) vTaskDelay(pdMS_TO_TICKS(s.flashMs - 120));
    }
}

void defaults(Settings& s) {
    static const uint8_t kPilotColours[kPilots][3] = {
        {255, 0, 0}, {0, 255, 0}, {0, 80, 255}, {255, 200, 0},
        {255, 0, 255}, {0, 255, 255}, {255, 100, 0}, {255, 255, 255}};
    s = Settings();
    s.brightness = 60;
    s.idle[0] = 0, s.idle[1] = 0, s.idle[2] = 255;
    memcpy(s.pilot, kPilotColours, sizeof s.pilot);
    s.flashMs = 400;
    s.beep = false;
}

struct Stored {
    uint8_t version;
    Settings settings;
};

}  // namespace

void begin() {
    defaults(current);
    nvs_handle_t h;
    if (nvs_flash_init() == ESP_OK && nvs_open("c5ui", NVS_READONLY, &h) == ESP_OK) {
        Stored stored;
        size_t size = sizeof stored;
        if (nvs_get_blob(h, "leds", &stored, &size) == ESP_OK && size == sizeof stored && stored.version == kVersion)
            current = stored.settings;
        nvs_close(h);
    }
    if (current.brightness > 100) current.brightness = 100;

    rmt_tx_channel_config_t tx = {};
    tx.gpio_num = (gpio_num_t)board::kLedData;
    tx.clk_src = RMT_CLK_SRC_DEFAULT;
    tx.resolution_hz = 10 * 1000 * 1000;
    tx.mem_block_symbols = 48;
    tx.trans_queue_depth = 1;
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
    if (rmt_new_tx_channel(&tx, &channel) != ESP_OK || rmt_new_bytes_encoder(&bytes, &encoder) != ESP_OK ||
        rmt_enable(channel) != ESP_OK) {
        ESP_LOGE(kTag, "RMT for the LEDs failed");
        return;
    }

    ledc_timer_config_t timer = {};
    timer.speed_mode = LEDC_LOW_SPEED_MODE;
    timer.duty_resolution = LEDC_TIMER_10_BIT;
    timer.timer_num = LEDC_TIMER_0;
    timer.freq_hz = 2700;
    timer.clk_cfg = LEDC_AUTO_CLK;
    ledc_channel_config_t ch = {};
    ch.gpio_num = board::kBuzzer;
    ch.speed_mode = LEDC_LOW_SPEED_MODE;
    ch.channel = LEDC_CHANNEL_0;
    ch.timer_sel = LEDC_TIMER_0;
    ch.duty = 0;
    beepReady = ledc_timer_config(&timer) == ESP_OK && ledc_channel_config(&ch) == ESP_OK;

    events = xQueueCreate(4, 1);
    xTaskCreate(task, "leds", 2560, nullptr, c5lt::kTaskPriority, nullptr);
}

void pass(uint8_t slot0Based) {
    if (events) xQueueSend(events, &slot0Based, 0);
}

void test() { pass(0xFF); }

void setRadioFault(bool fault) { radioFault = fault; }

Settings get() { return snapshot(); }

bool set(const Settings& s, bool persist) {
    Settings v = s;
    if (v.brightness > 100) v.brightness = 100;
    if (v.flashMs < 50) v.flashMs = 50;
    if (v.flashMs > 3000) v.flashMs = 3000;
    portENTER_CRITICAL(&lock);
    current = v;
    portEXIT_CRITICAL(&lock);
    if (!persist) return true;
    nvs_handle_t h;
    if (nvs_open("c5ui", NVS_READWRITE, &h) != ESP_OK) return false;
    Stored stored = {kVersion, v};
    bool ok = nvs_set_blob(h, "leds", &stored, sizeof stored) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

}  // namespace leds
