// SAM-M10Q GPS on UART1 (GPIO15 to its RXD, GPIO27 from its TXD) and its
// time pulse on GPIO0. From the board test firmware (gps.cpp). The sentences
// and pulses are turned into data by gps_nmea.cpp, the receiver is set up by
// gps_ubx.cpp; this file only moves bytes and pulse times there, from the
// peripheral task (periph.cpp).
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
#include "gps_nap.h"
#include "gps_nmea.h"
#include "gps_ubx.h"

namespace gps {
namespace {

const char* kTag = "gps";
constexpr uart_port_t kUart = UART_NUM_1;
// poll() empties it every 100 ms: under 400 bytes at 38400 baud. 1024 rides
// out a late poll, plus the 128-byte FIFO.
constexpr int kRxBuffer = 1024;

volatile uint32_t pulses;
volatile int64_t lastPulseUs;
portMUX_TYPE pulseLock = portMUX_INITIALIZER_UNLOCKED;

struct State {
    nmea::Receiver receiver;
    ubx::Setup setup;
    Nap nap;
    uint8_t frame[ubx::Setup::kMaxFrame];   // to send; here, not on the peripheral task's small stack
};
State* state;             // in LP RAM when it has room: it never feeds DMA
SemaphoreHandle_t lock;   // the state: peripheral task and web server

void IRAM_ATTR onPulse(void*) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL_ISR(&pulseLock);
    lastPulseUs = now;
    pulses = pulses + 1;
    portEXIT_CRITICAL_ISR(&pulseLock);
}

bool ok(esp_err_t e, const char* what) {
    if (e != ESP_OK) ESP_LOGE(kTag, "%s failed: %s", what, esp_err_to_name(e));
    return e == ESP_OK;
}

// The setup's step on the UART, outside the lock: sending waits for the bytes.
void apply(const ubx::Setup::Step& s, const uint8_t* out) {
    if (s.baud) {
        if (ok(uart_set_baudrate(kUart, s.baud), "UART1 baud rate")) ESP_LOGI(kTag, "UART1 at %lu baud", (unsigned long)s.baud);
        uart_flush_input(kUart);
    }
    if (!s.len) return;
    if (uart_write_bytes(kUart, out, s.len) != (int)s.len) ESP_LOGE(kTag, "UART1 write failed");
    // Out before the next rate change: 77 bytes at 9600 baud take 80 ms.
    ok(uart_wait_tx_done(kUart, pdMS_TO_TICKS(200)), "UART1 send");
}

}  // namespace

void begin() {
    void* mem = heap_caps_calloc_prefer(1, sizeof(State), 2, MALLOC_CAP_RTCRAM, MALLOC_CAP_8BIT);
    lock = xSemaphoreCreateMutex();
    if (!mem || !lock) {
        ESP_LOGE(kTag, "no memory: GPS off");
        return;
    }
    uart_config_t c = {};
    c.baud_rate = (int)ubx::kBaud;   // the setup's first guess
    c.data_bits = UART_DATA_8_BITS;
    c.parity = UART_PARITY_DISABLE;
    c.stop_bits = UART_STOP_BITS_1;
    c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    c.source_clk = UART_SCLK_DEFAULT;
    if (!ok(uart_driver_install(kUart, kRxBuffer, 0, 0, nullptr, 0), "UART1 driver")) {
        heap_caps_free(mem);
        return;
    }
    if (!ok(uart_param_config(kUart, &c), "UART1 setup") ||
        !ok(uart_set_pin(kUart, board::kGpsTx, board::kGpsRx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE), "UART1 pins")) {
        uart_driver_delete(kUart);
        heap_caps_free(mem);
        ESP_LOGE(kTag, "GPS off");
        return;
    }

    // Without the pulse the GPS still gives fix and UTC; pps stays 0.
    gpio_config_t pps = {};
    pps.pin_bit_mask = 1ULL << board::kGpsPps;
    pps.mode = GPIO_MODE_INPUT;
    pps.intr_type = GPIO_INTR_POSEDGE;
    if (ok(gpio_config(&pps), "time pulse pin"))
        ok(gpio_isr_handler_add((gpio_num_t)board::kGpsPps, onPulse, nullptr), "time pulse interrupt");
    state = new (mem) State();
}

void poll(int64_t nowUs, plan::Gps want) {
    if (!state) return;
    portENTER_CRITICAL(&pulseLock);
    uint32_t count = pulses;
    int64_t last = lastPulseUs;
    portEXIT_CRITICAL(&pulseLock);
    xSemaphoreTake(lock, portMAX_DELAY);
    nmea::Receiver& rx = state->receiver;
    rx.pulses(count, last);
    uint8_t buf[64];
    int n;
    while ((n = uart_read_bytes(kUart, buf, sizeof buf, 0)) > 0) rx.feed(buf, (size_t)n, nowUs);
    if (state->nap.step(nowUs, want, rx.clock().locked(nowUs))) state->setup.sleep();
    else state->setup.wake();
    ubx::Setup::Step step = state->setup.step(nowUs, rx.sentences(), rx.acks(), state->frame, sizeof state->frame);
    if (step.baud) rx.rateChanged();
    hw::GpsSetup result = state->setup.result();
    xSemaphoreGive(lock);
    apply(step, state->frame);

    static hw::GpsSetup logged = hw::GpsSetup::Pending;
    if (result != logged) {
        logged = result;
        if (result == hw::GpsSetup::Ok) ESP_LOGI(kTag, "receiver set up: four satellite systems, %lu baud", (unsigned long)ubx::kBaud);
        else if (result == hw::GpsSetup::Asleep) ESP_LOGW(kTag, "receiver in software standby");
        else if (result == hw::GpsSetup::Pending) ESP_LOGW(kTag, "the receiver went quiet or woke: setting it up again");
        else ESP_LOGE(kTag, "receiver setup: %s", hw::setupName(result));
    }
}

void snapshot(hw::Gps& out) {
    out = hw::Gps();
    if (!state) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    state->receiver.snapshot(esp_timer_get_time(), out);
    out.setup = state->setup.result();
    out.baud = state->setup.baud();
    xSemaphoreGive(lock);
}

bool toUtcUs(int64_t timerUs, int64_t* utcUs, uint32_t* errorMs) {
    if (!state) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool mapped = state->receiver.clock().toUtcUs(timerUs, utcUs, errorMs);
    xSemaphoreGive(lock);
    return mapped;
}

size_t describe(char* out, size_t cap) {
    if (!cap) return 0;
    hw::Gps g;
    snapshot(g);
    char link[80];
    snprintf(link, sizeof link, "%lu baud, receiver setup %s, %lu bad sentences", (unsigned long)g.baud,
             g.setup == hw::GpsSetup::Unknown ? "?" : hw::setupName(g.setup), (unsigned long)g.badSentences);
    int n;
    if (!state) {
        n = snprintf(out, cap, "GPS: not running (see /log)\n");
    } else if (!g.nmeaAgeMs.known) {
        n = snprintf(out, cap, "GPS: no data from the receiver; %s\n", link);
    } else {
        char pulse[48], drift[32] = "", view[96] = "unknown";
        if (g.ppsAgeMs.known) snprintf(pulse, sizeof pulse, "last %.1f s ago", g.ppsAgeMs.value / 1000.0);
        else snprintf(pulse, sizeof pulse, "none (normal without a fix)");
        if (g.ppm.known) snprintf(drift, sizeof drift, ", timer clock %+.2f ppm", (double)g.ppm.value);
        if (g.inView.known) {
            int v = snprintf(view, sizeof view, "%d", g.inView.value);
            const char* sep = " (";
            for (int i = 0; i < hw::kGnssCount; ++i) {
                if (!g.inViewBy[i].known || v < 0 || (size_t)v >= sizeof view) continue;
                v += snprintf(view + v, sizeof view - v, "%s%s %d", sep, hw::kGnssNames[i], g.inViewBy[i].value);
                sep = ", ";
            }
            if (*sep == ',' && v > 0 && (size_t)v < sizeof view) snprintf(view + v, sizeof view - v, ")");
        }
        n = snprintf(out, cap,
                     "GPS: %s, %d satellites used, %s in view, UTC %s; time pulses %lu, %s%s; last data %.1f s ago; "
                     "%s\n",
                     g.fix ? "fix" : "no fix", g.sats, view, g.utc[0] ? g.utc : "(unknown)", (unsigned long)g.pps,
                     pulse, drift, g.nmeaAgeMs.value / 1000.0, link);
    }
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace gps
