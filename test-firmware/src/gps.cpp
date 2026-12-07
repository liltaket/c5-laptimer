// SAM-M10Q on UART1, and its time pulse.
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_timer.h"
#include "logic.h"

namespace gps {
namespace {

constexpr uart_port_t kUart = UART_NUM_1;
volatile uint32_t pulses;
volatile int64_t firstPulseUs, lastPulseUs;

void IRAM_ATTR onPulse(void*) {
    int64_t now = esp_timer_get_time();
    if (!pulses) firstPulseUs = now;
    lastPulseUs = now;
    ++pulses;
}

struct Listen {
    int sentences = 0, fix = 0, sats = 0;
};

Listen listen(int ms) {
    Listen out;
    char line[128];
    size_t len = 0;
    int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
    while (esp_timer_get_time() < end) {
        uint8_t c;
        if (uart_read_bytes(kUart, &c, 1, 1) != 1) continue;
        if (c == '$') len = 0;
        if (c == '\r' || c == '\n') {
            line[len] = 0;
            if (logic::nmeaValid(line)) {
                ++out.sentences;
                int fix, sats;
                if (logic::parseGga(line, &fix, &sats)) out.fix = fix, out.sats = sats;
            }
            len = 0;
        } else if (len < sizeof line - 1) {
            line[len++] = (char)c;
        }
    }
    return out;
}

// Ask for UBX-MON-VER: proves the ESP -> GPS wire as well.
bool askVersion(char* version, size_t cap) {
    static const uint8_t kPoll[] = {0xB5, 0x62, 0x0A, 0x04, 0x00, 0x00, 0x0E, 0x34};
    uart_flush_input(kUart);
    uart_write_bytes(kUart, kPoll, sizeof kPoll);
    static const uint8_t kHead[] = {0xB5, 0x62, 0x0A, 0x04};
    size_t match = 0, skip = 0, got = 0;
    char text[31] = {};
    int64_t end = esp_timer_get_time() + 1500000;
    while (esp_timer_get_time() < end) {
        uint8_t c;
        if (uart_read_bytes(kUart, &c, 1, 1) != 1) continue;
        if (match < sizeof kHead) {
            match = c == kHead[match] ? match + 1 : (c == kHead[0] ? 1 : 0);
        } else if (skip < 2) {
            ++skip;   // length
        } else {
            text[got++] = (char)c;
            if (got == 30) {
                snprintf(version, cap, "%s", text);
                return true;
            }
        }
    }
    return false;
}

}  // namespace

void begin() {
    uart_config_t cfg = {};
    cfg.baud_rate = 9600;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.source_clk = UART_SCLK_DEFAULT;
    ESP_ERROR_CHECK(uart_driver_install(kUart, 2048, 0, 0, nullptr, 0));
    ESP_ERROR_CHECK(uart_param_config(kUart, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(kUart, board::kGpsTx, board::kGpsRx, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    gpio_config_t pps = {};
    pps.pin_bit_mask = 1ULL << board::kGpsPps;
    pps.mode = GPIO_MODE_INPUT;
    pps.intr_type = GPIO_INTR_POSEDGE;
    ESP_ERROR_CHECK(gpio_config(&pps));
    ESP_ERROR_CHECK(gpio_isr_handler_add((gpio_num_t)board::kGpsPps, onPulse, nullptr));
}

void testUart() {
    app::report(app::kGps, app::Status::Running);
    static const int kBauds[] = {9600, 38400, 115200};
    for (int baud : kBauds) {
        uart_set_baudrate(kUart, baud);
        uart_flush_input(kUart);
        Listen heard = listen(2500);
        if (!heard.sentences) continue;
        char version[32] = "";
        if (!askVersion(version, sizeof version)) {
            app::report(app::kGps, app::Status::Fail, "NMEA at %d baud, but no reply to a command (ESP -> GPS wire?)", baud);
            return;
        }
        app::report(app::kGps, heard.fix ? app::Status::Pass : app::Status::Warn,
                    "%d baud, %s, fix %d, %d satellites%s", baud, version, heard.fix, heard.sats,
                    heard.fix ? "" : " (needs open sky)");
        return;
    }
    app::report(app::kGps, app::Status::Fail, "no valid NMEA from the module");
}

void testPps(int seconds) {
    app::report(app::kPps, app::Status::Running);
    gpio_intr_disable((gpio_num_t)board::kGpsPps);
    pulses = 0;
    gpio_intr_enable((gpio_num_t)board::kGpsPps);
    for (int i = 0; i < seconds; ++i) {
        app::sleepMs(1000);
        if (app::key() >= 0) break;
    }
    gpio_intr_disable((gpio_num_t)board::kGpsPps);
    uint32_t n = pulses;
    int64_t span = lastPulseUs - firstPulseUs;
    gpio_intr_enable((gpio_num_t)board::kGpsPps);
    if (n < 2) {
        app::report(app::kPps, app::Status::Warn, "%u pulses in %d s (none is normal without a satellite fix)",
                    (unsigned)n, seconds);
        return;
    }
    double interval = (double)span / (n - 1);
    double ppm = interval - 1e6;   // against a 1 s pulse, 1 us is 1 ppm
    bool good = ppm > -100 && ppm < 100;
    app::report(app::kPps, good ? app::Status::Pass : app::Status::Fail,
                "%u pulses, mean interval %.1f us: timer clock %+.1f ppm against GPS", (unsigned)n, interval, ppm);
}

}  // namespace gps
