// SAM-M10Q GPS on UART1 (GPIO15 to its RXD, GPIO27 from its TXD) and its
// time pulse on GPIO0. For now only shown on the status page: fix,
// satellites, UTC time and pulses. From the board test firmware (gps.cpp).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "c5lt.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace gps {
namespace {

const char* kTag = "gps";
constexpr uart_port_t kUart = UART_NUM_1;
constexpr int kBaud = 9600;

volatile uint32_t pulses;
volatile int64_t lastPulseUs;

struct State {
    uint32_t sentences = 0, badSentences = 0;
    int64_t lastSentenceUs = 0;
    int fix = 0;        // GGA quality: 0 none, 1 GPS, 2 DGPS, ...
    int used = 0;       // satellites used (GGA)
    int inView = 0;     // satellites in view (GSV, all systems summed per cycle)
    char utc[9] = "";   // hh:mm:ss from RMC
    char date[11] = ""; // yyyy-mm-dd from RMC
} st;
int gsvSum = 0;   // in-view count being summed over one GSV group per system

void IRAM_ATTR onPulse(void*) {
    lastPulseUs = esp_timer_get_time();
    pulses = pulses + 1;
}

bool checksumOk(const char* line) {
    if (line[0] != '$') return false;
    const char* star = strchr(line, '*');
    if (!star || !star[1] || !star[2]) return false;
    uint8_t x = 0;
    for (const char* p = line + 1; p < star; ++p) x ^= (uint8_t)*p;
    char hex[3] = {star[1], star[2], 0};
    char* end = nullptr;
    long v = strtol(hex, &end, 16);
    return end == hex + 2 && (uint8_t)v == x;
}

// Pointer to field n (0 = sentence name), or nullptr.
const char* field(const char* line, int n) {
    const char* p = line;
    for (int i = 0; i < n; ++i) {
        p = strchr(p, ',');
        if (!p) return nullptr;
        ++p;
    }
    return p;
}

void parse(const char* line) {
    if (strlen(line) < 7) return;
    const char* type = line + 3;   // after "$GP", "$GN", ...
    if (!strncmp(type, "GGA", 3)) {
        const char* q = field(line, 6);
        const char* n = field(line, 7);
        if (q) st.fix = atoi(q);
        if (n) st.used = atoi(n);
    } else if (!strncmp(type, "RMC", 3)) {
        const char* t = field(line, 1);
        const char* d = field(line, 9);
        if (t && t[0] != ',' && strlen(t) >= 6)
            snprintf(st.utc, sizeof st.utc, "%.2s:%.2s:%.2s", t, t + 2, t + 4);
        if (d && d[0] != ',' && strlen(d) >= 6)
            snprintf(st.date, sizeof st.date, "20%.2s-%.2s-%.2s", d + 4, d + 2, d);
    } else if (!strncmp(type, "GSV", 3)) {
        // $xxGSV,total,number,inView,...: count each system's first message.
        const char* num = field(line, 2);
        const char* view = field(line, 3);
        if (num && view && atoi(num) == 1) gsvSum += atoi(view);
    }
}

void readTask(void*) {
    char line[128];
    size_t len = 0;
    int64_t lastRmcUs = 0;
    for (;;) {
        uint8_t buf[64];
        int n = uart_read_bytes(kUart, buf, sizeof buf, pdMS_TO_TICKS(200));
        for (int i = 0; i < n; ++i) {
            char c = (char)buf[i];
            if (c == '$') len = 0;
            if (c == '\r' || c == '\n') {
                if (!len) continue;
                line[len] = 0;
                len = 0;
                if (!checksumOk(line)) {
                    ++st.badSentences;
                    continue;
                }
                ++st.sentences;
                st.lastSentenceUs = esp_timer_get_time();
                // One fix cycle starts with RMC: publish last cycle's GSV sum.
                if (strlen(line) > 6 && !strncmp(line + 3, "RMC", 3)) {
                    if (lastRmcUs) st.inView = gsvSum;
                    gsvSum = 0;
                    lastRmcUs = st.lastSentenceUs;
                }
                parse(line);
            } else if (len < sizeof line - 1) {
                line[len++] = c;
            }
        }
    }
}

}  // namespace

void begin() {
    uart_config_t c = {};
    c.baud_rate = kBaud;
    c.data_bits = UART_DATA_8_BITS;
    c.parity = UART_PARITY_DISABLE;
    c.stop_bits = UART_STOP_BITS_1;
    c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    c.source_clk = UART_SCLK_DEFAULT;
    // 9600 baud is under 200 bytes between two reads (readTask waits at most
    // 200 ms): 512 holds that twice over, plus the 128-byte FIFO.
    if (uart_driver_install(kUart, 512, 0, 0, nullptr, 0) != ESP_OK) {
        ESP_LOGE(kTag, "UART1 failed");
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

    xTaskCreate(readTask, "gps", 3072, nullptr, c5lt::kTaskPriority, nullptr);
}

size_t describe(char* out, size_t cap) {
    if (!cap) return 0;
    int64_t now = esp_timer_get_time();
    static const char* const kFix[] = {"no fix", "fix", "DGPS fix", "PPS fix", "RTK", "float RTK", "estimated"};
    const char* fix = st.fix >= 0 && st.fix <= 6 ? kFix[st.fix] : "fix?";
    int n;
    if (!st.sentences) {
        n = snprintf(out, cap, "GPS: no data from the receiver (%lu bad sentences)\n", (unsigned long)st.badSentences);
    } else {
        char pulse[40];
        if (pulses) snprintf(pulse, sizeof pulse, "last %.1f s ago", (now - lastPulseUs) / 1e6);
        else snprintf(pulse, sizeof pulse, "none (normal without a fix)");
        n = snprintf(out, cap,
                     "GPS: %s, %d satellites used, %d in view, UTC %s %s; time pulses %lu, %s; "
                     "last data %.1f s ago\n",
                     fix, st.used, st.inView, st.date[0] ? st.date : "(no date)", st.utc[0] ? st.utc : "--:--:--",
                     (unsigned long)pulses, pulse, (now - st.lastSentenceUs) / 1e6);
    }
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace gps
