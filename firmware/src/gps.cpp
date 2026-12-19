// SAM-M10Q GPS on UART1 (GPIO15 to its RXD, GPIO27 from its TXD) and its
// time pulse on GPIO0. From the board test firmware (gps.cpp). The sentences
// and pulses are turned into data by gps_nmea.cpp; this file only moves bytes
// and pulse times there, from the peripheral task (periph.cpp).
#include "gps.h"

#include <new>
#include <stdio.h>

#include "board.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "gps_nmea.h"

namespace gps {
namespace {

const char* kTag = "gps";
constexpr uart_port_t kUart = UART_NUM_1;
constexpr int kBaud = 9600;

volatile uint32_t pulses;
volatile int64_t lastPulseUs;
portMUX_TYPE pulseLock = portMUX_INITIALIZER_UNLOCKED;

nmea::Receiver* receiver;   // in LP RAM when it has room: it never feeds DMA
SemaphoreHandle_t lock;     // the receiver: peripheral task and web server

void IRAM_ATTR onPulse(void*) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL_ISR(&pulseLock);
    lastPulseUs = now;
    pulses = pulses + 1;
    portEXIT_CRITICAL_ISR(&pulseLock);
}

}  // namespace

void begin() {
    void* mem = heap_caps_calloc_prefer(1, sizeof(nmea::Receiver), 2, MALLOC_CAP_RTCRAM, MALLOC_CAP_8BIT);
    lock = xSemaphoreCreateMutex();
    if (!mem || !lock) {
        ESP_LOGE(kTag, "no memory: GPS off");
        return;
    }
    uart_config_t c = {};
    c.baud_rate = kBaud;
    c.data_bits = UART_DATA_8_BITS;
    c.parity = UART_PARITY_DISABLE;
    c.stop_bits = UART_STOP_BITS_1;
    c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    c.source_clk = UART_SCLK_DEFAULT;
    // poll() empties it every 100 ms, under 100 bytes at 9600 baud: 512
    // rides out a late poll, plus the 128-byte FIFO.
    if (uart_driver_install(kUart, 512, 0, 0, nullptr, 0) != ESP_OK) {
        ESP_LOGE(kTag, "UART1 failed");
        heap_caps_free(mem);
        return;
    }
    uart_param_config(kUart, &c);
    uart_set_pin(kUart, board::kGpsTx, board::kGpsRx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);

    gpio_config_t pps = {};
    pps.pin_bit_mask = 1ULL << board::kGpsPps;
    pps.mode = GPIO_MODE_INPUT;
    pps.intr_type = GPIO_INTR_POSEDGE;
    gpio_config(&pps);
    gpio_isr_handler_add((gpio_num_t)board::kGpsPps, onPulse, nullptr);
    receiver = new (mem) nmea::Receiver();
}

void poll(int64_t nowUs) {
    if (!receiver) return;
    portENTER_CRITICAL(&pulseLock);
    uint32_t count = pulses;
    int64_t last = lastPulseUs;
    portEXIT_CRITICAL(&pulseLock);
    xSemaphoreTake(lock, portMAX_DELAY);
    receiver->pulses(count, last);
    uint8_t buf[64];
    int n;
    while ((n = uart_read_bytes(kUart, buf, sizeof buf, 0)) > 0) receiver->feed(buf, (size_t)n, nowUs);
    xSemaphoreGive(lock);
}

void snapshot(hw::Gps& out) {
    out = hw::Gps();
    if (!receiver) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    receiver->snapshot(esp_timer_get_time(), out);
    xSemaphoreGive(lock);
}

bool toUtcUs(int64_t timerUs, int64_t* utcUs) {
    if (!receiver) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool ok = receiver->clock().toUtcUs(timerUs, utcUs);
    xSemaphoreGive(lock);
    return ok;
}

size_t describe(char* out, size_t cap) {
    if (!cap) return 0;
    hw::Gps g;
    snapshot(g);
    uint32_t bad = 0;
    if (receiver) {
        xSemaphoreTake(lock, portMAX_DELAY);
        bad = receiver->bad();
        xSemaphoreGive(lock);
    }
    int n;
    if (!receiver) {
        n = snprintf(out, cap, "GPS: not running (see /log)\n");
    } else if (!g.nmeaAgeMs.known) {
        n = snprintf(out, cap, "GPS: no data from the receiver (%lu bad sentences)\n", (unsigned long)bad);
    } else {
        char pulse[48], drift[32] = "";
        if (g.ppsAgeMs.known) snprintf(pulse, sizeof pulse, "last %.1f s ago", g.ppsAgeMs.value / 1000.0);
        else snprintf(pulse, sizeof pulse, "none (normal without a fix)");
        if (g.ppm.known) snprintf(drift, sizeof drift, ", timer clock %+.2f ppm", (double)g.ppm.value);
        n = snprintf(out, cap,
                     "GPS: %s, %d satellites used, %d in view, UTC %s; time pulses %lu, %s%s; last data %.1f s ago\n",
                     g.fix ? "fix" : "no fix", g.sats, g.inView, g.utc[0] ? g.utc : "(unknown)", (unsigned long)g.pps,
                     pulse, drift, g.nmeaAgeMs.value / 1000.0);
    }
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace gps
