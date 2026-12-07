// The ESP32 side of the SX1281 driver (sx1281.h holds the transmit limits)
// and the three radio tests.
#include <stdio.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "sx1281.h"

namespace lora {
namespace {

// GPIO4 and GPIO5 are JTAG pins after reset, so the pad is switched to plain
// GPIO. The level is set first so an output never starts high.
void pin(int num, gpio_mode_t mode, int level = 0) {
    if (mode == GPIO_MODE_OUTPUT) gpio_set_level((gpio_num_t)num, level);
    esp_rom_gpio_pad_select_gpio(num);
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << num;
    cfg.mode = mode;
    ESP_ERROR_CHECK(gpio_config(&cfg));
}

class EspHal : public sx::Hal {
public:
    spi_device_handle_t spi = nullptr;
    bool transfer(const uint8_t* tx, uint8_t* rx, size_t n) override {
        if (!spi) return false;
        spi_transaction_t t = {};
        t.length = 8 * n;
        t.tx_buffer = tx;
        t.rx_buffer = rx;
        return spi_device_transmit(spi, &t) == ESP_OK;
    }
    bool busy() override { return gpio_get_level((gpio_num_t)board::kLoraBusy); }
    bool dio1() override { return gpio_get_level((gpio_num_t)board::kLoraDio1); }
    void nreset(bool level) override { gpio_set_level((gpio_num_t)board::kLoraNrst, level); }
    void txen(bool level) override { gpio_set_level((gpio_num_t)board::kLoraTxen, level); }
    void rxen(bool level) override { gpio_set_level((gpio_num_t)board::kLoraRxen, level); }
    void delayMs(uint32_t ms) override {
        if (ms < 10) esp_rom_delay_us(ms * 1000);
        else app::sleepMs(ms);
    }
    uint32_t millis() override { return (uint32_t)(esp_timer_get_time() / 1000); }
};

EspHal hal;
sx::Radio radio(hal);

bool meanRssi(bool lnaOn, float* mean) {
    if (!radio.startReceive(lnaOn)) return false;
    app::sleepMs(5);
    float sum = 0;
    for (int i = 0; i < 100; ++i) {
        float v;
        if (!radio.rssi(&v)) return false;
        sum += v;
        app::sleepMs(2);
    }
    radio.standby();
    *mean = sum / 100;
    return true;
}

}  // namespace

// Runs first at boot: the front end off and the radio reset to idle.
void begin() {
    pin(board::kLoraTxen, GPIO_MODE_OUTPUT);
    pin(board::kLoraRxen, GPIO_MODE_OUTPUT);
    pin(board::kLoraNrst, GPIO_MODE_OUTPUT);
    pin(board::kLoraBusy, GPIO_MODE_INPUT);
    pin(board::kLoraDio1, GPIO_MODE_INPUT);
    esp_rom_delay_us(2000);
    gpio_set_level((gpio_num_t)board::kLoraNrst, 1);
}

// Called once the SPI bus exists.
static bool attach() {
    if (hal.spi) return true;
    spi_device_interface_config_t dev = {};
    dev.mode = 0;
    dev.clock_speed_hz = 8 * 1000 * 1000;
    dev.spics_io_num = board::kLoraNss;
    dev.queue_size = 2;
    return spi_bus_add_device(SPI2_HOST, &dev, &hal.spi) == ESP_OK;
}

void testReceive() {
    app::report(app::kLoraRx, app::Status::Running);
    float on = 0, off = 0;
    if (!attach() || !radio.begin() || !meanRssi(true, &on) || !meanRssi(false, &off)) {
        app::report(app::kLoraRx, app::Status::Fail, "%s", radio.error());
    } else {
        app::report(app::kLoraRx, app::Status::Pass,
                    "SPI ok, chip firmware 0x%04X, noise %.1f dBm with the receive amplifier on, %.1f dBm off",
                    radio.firmwareVersion(), on, off);
    }
    radio.powerDown();
}

void testTransmit(int dbm, int packets) {
    app::report(app::kLoraTx, app::Status::Running);
    if (packets < 1) packets = 1;
    if (packets > 20) packets = 20;
    int power = sx::clampTxDbm(dbm);
    if (power != dbm) printf("Power limited to %d dBm (allowed %d to %d).\n", power, sx::kMinTxDbm, sx::kMaxTxDbm);
    if (!attach() || !radio.begin()) {
        app::report(app::kLoraTx, app::Status::Fail, "%s", radio.error());
        radio.powerDown();
        return;
    }
    int sent = 0, wire = 0;
    for (int i = 0; i < packets; ++i) {
        char msg[24];
        int n = snprintf(msg, sizeof msg, "C5TIMER TEST %d", i);
        sx::TxResult r;
        radio.arm();
        if (!radio.transmit((const uint8_t*)msg, n, power, r)) break;
        ++sent;
        wire += r.dio1Seen;
        printf("  packet %d sent at %d dBm into the amplifier, %u ms\n", i, r.dbm, (unsigned)r.ms);
        app::sleepMs(250);
    }
    if (sent < packets) {
        app::report(app::kLoraTx, app::Status::Fail, "%d of %d sent: %s", sent, packets, radio.error());
    } else if (wire < sent) {
        app::report(app::kLoraTx, app::Status::Fail, "TxDone reported but DIO1 did not follow");
    } else {
        app::report(app::kLoraTx, app::Status::Pass,
                    "%d packets at %d dBm, 2440 MHz. RF output not measured: check with a second receiver", sent, power);
    }
    radio.powerDown();
}

void listen(int seconds) {
    if (!attach() || !radio.begin() || !radio.startReceive(true)) {
        printf("radio: %s\n", radio.error());
        radio.powerDown();
        return;
    }
    printf("Listening %d s for packets from a second board (any key stops).\n", seconds);
    int count = 0;
    int64_t end = esp_timer_get_time() + (int64_t)seconds * 1000000;
    while (esp_timer_get_time() < end && app::key() < 0) {
        sx::Packet p;
        if (radio.receive(p, 100)) {
            ++count;
            printf("  \"%.*s\"  RSSI %.1f dBm  SNR %.1f dB\n", p.len, (const char*)p.data, p.rssiDbm, p.snrDb);
        }
        app::sleepMs(5);
    }
    printf("%d packets.\n", count);
    radio.powerDown();
}

}  // namespace lora
