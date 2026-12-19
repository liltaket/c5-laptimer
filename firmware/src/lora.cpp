// The SX1281 on the shared SPI bus (CS GPIO23, BUSY 24, DIO1 25, RESET 26)
// behind the AT2401C front end (TXEN GPIO4, RXEN GPIO5). sx1281.cpp holds
// the driver and the transmit limits; this file gives it the pins and the
// bus, keeps it receiving, and measures the noise floor.
//
// Receive: LoRa at 2440 MHz, SF7, 812 kHz, CR 4/5, explicit header, CRC on:
// the board test firmware's settings, so a second board running it can send
// packets for this one to count. SF7 at the widest bandwidth keeps a packet
// a few milliseconds long.
//
// The SPI bus is the W5500's too: each transfer is a few bytes at 8 MHz and
// takes the bus on its own (spi_device_transmit), so Ethernet never waits
// long. The chip is polled from the peripheral task every 100 ms; DIO1
// (RxDone) only sets a flag. Transfers use one small DMA-capable buffer
// allocated once.
#include "lora.h"

#include <string.h>

#include "board.h"
#include "c5lt.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lora_packet.h"
#include "sx1281.h"

namespace lora {
namespace {

const char* kTag = "lora";
constexpr int64_t kNoiseEveryUs = 2 * 1000000;
constexpr int64_t kRetryUs = 60 * 1000000;
constexpr int kNoiseReadings = 4;
constexpr int kTestPackets = 5;
constexpr int kTestDbm = -18;
static_assert(kTestDbm == sx::kMinTxDbm && sx::txPowerAllowed(kTestDbm), "the test sends at the lowest power");
static_assert(sx::kFrequencyHz == (uint32_t)kFreqMhz * 1000000u, "one frequency");
constexpr size_t kXfer = 3 + sx::kMaxPayload;   // the longest transfer (ReadBuffer)
// The receive half starts on a word boundary too: the SPI driver copies an
// unaligned receive buffer through a DMA buffer it allocates on every
// transfer, out of the DMA memory Ethernet needs.
constexpr size_t kRxOffset = (kXfer + 3) & ~(size_t)3;

class EspHal : public sx::Hal {
public:
    spi_device_handle_t spi = nullptr;
    uint8_t* buf = nullptr;   // transmit half, then receive half at kRxOffset; DMA-capable, word aligned
    bool transfer(const uint8_t* tx, uint8_t* rx, size_t n) override {
        if (!spi || !buf || n > kXfer) return false;
        memcpy(buf, tx, n);
        spi_transaction_t t = {};
        t.length = 8 * n;
        t.tx_buffer = buf;
        t.rx_buffer = rx ? buf + kRxOffset : nullptr;
        if (spi_device_transmit(spi, &t) != ESP_OK) return false;
        if (rx) memcpy(rx, buf + kRxOffset, n);
        return true;
    }
    bool busy() override { return gpio_get_level((gpio_num_t)board::kLoraBusy); }
    bool dio1() override { return gpio_get_level((gpio_num_t)board::kLoraDio1); }
    void nreset(bool level) override { gpio_set_level((gpio_num_t)board::kLoraNrst, level); }
    void txen(bool level) override { gpio_set_level((gpio_num_t)board::kLoraTxen, level); }
    void rxen(bool level) override { gpio_set_level((gpio_num_t)board::kLoraRxen, level); }
    // Sleeps rather than spins: this task runs above the scan task.
    void delayMs(uint32_t ms) override { vTaskDelay(ms ? pdMS_TO_TICKS(ms) : 1); }
    uint32_t millis() override { return (uint32_t)(esp_timer_get_time() / 1000); }
};

EspHal hal;
sx::Radio radio(hal);
SemaphoreHandle_t lock;   // the radio: peripheral task and the transmit test
volatile bool rxDone;     // DIO1 rose

// Shown by /api/hw; written under lock.
struct Shown {
    bool present = false;
    const char* state = "off";
    const char* error = nullptr;
    float noise = 0;
    bool haveNoise = false;
    uint32_t packets = 0, ours = 0;
    float lastRssi = 0;
    bool haveRssi = false;
} shown;
int64_t nextStartUs, nextNoiseUs;
uint16_t txSeq;

void onDio1(void*) { rxDone = true; }

// GPIO4 and GPIO5 are JTAG pins after reset, so the pad is switched to plain
// GPIO. The level is set first so an output never starts high.
void pin(int num, gpio_mode_t mode, int level = 0) {
    if (mode == GPIO_MODE_OUTPUT) gpio_set_level((gpio_num_t)num, level);
    esp_rom_gpio_pad_select_gpio(num);
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << num;
    cfg.mode = mode;
    cfg.intr_type = num == board::kLoraDio1 ? GPIO_INTR_POSEDGE : GPIO_INTR_DISABLE;
    gpio_config(&cfg);
    if (mode == GPIO_MODE_OUTPUT) gpio_set_level((gpio_num_t)num, level);
}

void failed(const char* what) {
    const char* why = radio.error();
    if (shown.error != why) ESP_LOGE(kTag, "%s: %s", what, why);
    radio.powerDown();
    shown.state = "error";
    shown.error = why;
    shown.haveNoise = false;
}

// Chip up and receiving, or an error and a retry later.
void start(int64_t nowUs) {
    nextStartUs = nowUs + kRetryUs;
    bool ok = radio.begin();
    uint16_t v = radio.firmwareVersion();
    shown.present = ok || (v != 0 && v != 0xFFFF);
    if (!ok) return failed("SX1281 start");
    if (!radio.startReceive(true)) return failed("SX1281 receive");
    if (strcmp(shown.state, "rx")) ESP_LOGW(kTag, "SX1281 firmware 0x%04X receiving at %d MHz", v, kFreqMhz);
    shown.state = "rx";
    shown.error = nullptr;
    nextNoiseUs = nowUs;
}

void receive() {
    for (int i = 0; i < 4; ++i) {   // a few at most per poll
        sx::Packet p;
        int got = radio.pollReceive(p);
        if (got < 0) return failed("SX1281 receive");
        if (!got) return;
        ++shown.packets;
        shown.lastRssi = p.rssiDbm;
        shown.haveRssi = true;
        lorapkt::Packet d;
        if (lorapkt::decode(p.data, p.len, d)) ++shown.ours;   // nothing acts on them yet
    }
}

void measureNoise() {
    float sum = 0;
    for (int i = 0; i < kNoiseReadings; ++i) {
        float v;
        if (!radio.rssi(&v)) return failed("SX1281 RSSI");
        sum += v;
        if (i + 1 < kNoiseReadings) vTaskDelay(1);
    }
    shown.noise = sum / kNoiseReadings;
    shown.haveNoise = true;
}

}  // namespace

void begin() {
    lock = xSemaphoreCreateMutex();
    hal.buf = (uint8_t*)heap_caps_aligned_alloc(4, kRxOffset + kXfer, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!lock || !hal.buf) {
        ESP_LOGE(kTag, "no memory: LoRa off");
        return;
    }
    // Front end off first; c5lt::safePins() did so at boot already.
    pin(board::kLoraTxen, GPIO_MODE_OUTPUT);
    pin(board::kLoraRxen, GPIO_MODE_OUTPUT);
    pin(board::kLoraNrst, GPIO_MODE_OUTPUT, 1);
    pin(board::kLoraBusy, GPIO_MODE_INPUT);
    pin(board::kLoraDio1, GPIO_MODE_INPUT);
    gpio_isr_handler_add((gpio_num_t)board::kLoraDio1, onDio1, nullptr);
    spi_device_interface_config_t dev = {};
    dev.mode = 0;
    dev.clock_speed_hz = 8 * 1000 * 1000;
    dev.spics_io_num = board::kLoraNss;
    dev.queue_size = 1;
    if (spi_bus_add_device(SPI2_HOST, &dev, &hal.spi) != ESP_OK) {
        ESP_LOGE(kTag, "SPI device failed: LoRa off");
        hal.spi = nullptr;
        shown.state = "error";
        shown.error = "SPI device failed";
    }
}

void poll(int64_t nowUs) {
    if (!lock || !hal.spi) return;
    if (xSemaphoreTake(lock, 0) != pdTRUE) return;   // a transmit test is running
    if (!radio.ready()) {
        if (nowUs >= nextStartUs) start(nowUs);
    } else {
        if (rxDone || hal.dio1()) {
            rxDone = false;
            receive();
        }
        if (radio.ready() && nowUs >= nextNoiseUs) {
            nextNoiseUs = nowUs + kNoiseEveryUs;
            measureNoise();
        }
    }
    xSemaphoreGive(lock);
}

void snapshot(hw::Lora& out) {
    out = hw::Lora();
    out.freqMhz = kFreqMhz;
    out.txEnabled = C5LT_LORA_TX;
    if (!lock) {
        out.state = "error";
        out.error = "no memory";
        return;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    out.present = shown.present;
    out.state = shown.state;
    out.error = shown.error;
    if (shown.haveNoise) out.noiseDbm.set(shown.noise);
    out.rxPackets = shown.packets;
    if (shown.haveRssi) out.lastRssiDbm.set(shown.lastRssi);
    xSemaphoreGive(lock);
}

TxTest txTest() {
    TxTest r;
#if !C5LT_LORA_TX
    r.error = "this build does not transmit";
    return r;
#else
    if (!lock || !hal.spi) {
        r.error = "LoRa not running";
        return r;
    }
    if (xSemaphoreTake(lock, pdMS_TO_TICKS(1000)) != pdTRUE) {
        r.error = "radio busy";
        return r;
    }
    int64_t now = esp_timer_get_time();
    if (!radio.ready()) start(now);
    if (!radio.ready()) {
        r.error = radio.error();
    } else {
        shown.state = "tx";
        static const char kBody[] = "C5LT TX TEST";
        for (int i = 0; i < kTestPackets; ++i) {
            uint8_t pkt[sx::kMaxPayload];
            size_t n = lorapkt::encode(lorapkt::kTypeTest, txSeq++, (const uint8_t*)kBody, sizeof kBody - 1, pkt, sizeof pkt);
            sx::TxResult tx;
            // The web server that calls this runs below the scan; above it for
            // the packet, so the amplifier goes off right after TxDone instead
            // of waiting for the scan to lend the CPU.
            UBaseType_t prio = uxTaskPriorityGet(nullptr);
            vTaskPrioritySet(nullptr, c5lt::kScanPriority + 1);
            radio.arm();
            bool ok = radio.transmit(pkt, n, kTestDbm, tx);
            vTaskPrioritySet(nullptr, prio);
            r.sent += ok;
            r.txDone += tx.txDone;
            if (!ok) {
                r.error = radio.error();
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        ESP_LOGW(kTag, "transmit test: %d of %d packets sent at %d dBm%s%s", r.sent, kTestPackets, kTestDbm,
                 r.error ? ": " : "", r.error ? r.error : "");
        r.ok = r.sent == kTestPackets && r.txDone == kTestPackets;
        if (r.ok && !radio.startReceive(true)) failed("SX1281 receive");
        else if (!r.ok) failed("SX1281 transmit");
        else shown.state = "rx";
        rxDone = false;
        nextStartUs = now;   // after a failure, start again at the next poll
    }
    xSemaphoreGive(lock);
    return r;
#endif
}

}  // namespace lora
