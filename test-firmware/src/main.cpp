// C5 lap timer board test firmware: boot checks, then a USB console.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "board.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sx1281.h"

namespace app {
namespace {

const char* const kName[kTestCount] = {"Chip", "Charger", "PoE input", "LEDs", "Buzzer", "GPS", "GPS pulse",
                                       "Ethernet", "LoRa receive", "LoRa send", "5.8 GHz", "VTX signal", "Lap pass"};
Status statuses[kTestCount];
char details[kTestCount][180];
SemaphoreHandle_t lock;

const char* word(Status s) {
    switch (s) {
        case Status::Running: return "....";
        case Status::Pass: return "PASS";
        case Status::Warn: return "WARN";
        case Status::Fail: return "FAIL";
        default: return "  - ";
    }
}

bool afterCr;

int readChar(TickType_t wait) {
    uint8_t c;
    while (usb_serial_jtag_read_bytes(&c, 1, wait) == 1) {
        bool skip = c == '\n' && afterCr;   // CR LF counts as one Enter
        afterCr = c == '\r';
        if (!skip) return c == '\r' ? '\n' : c;
    }
    return -1;
}

}  // namespace

void sleepMs(uint32_t ms) {
    TickType_t ticks = pdMS_TO_TICKS(ms);
    vTaskDelay(ticks ? ticks : 1);
}

void showResultsOnLeds() {
    leds::fill(0, 0, 0);
    for (int i = 0; i < kTestCount; ++i) {
        switch (statuses[i]) {
            case Status::Running: leds::set(i, 0, 0, 255); break;
            case Status::Pass: leds::set(i, 0, 255, 0); break;
            case Status::Warn: leds::set(i, 255, 150, 0); break;
            case Status::Fail: leds::set(i, 255, 0, 0); break;
            default: break;
        }
    }
    leds::show();
}

void report(Test test, Status status, const char* fmt, ...) {
    xSemaphoreTake(lock, portMAX_DELAY);
    statuses[test] = status;
    va_list args;
    va_start(args, fmt);
    vsnprintf(details[test], sizeof details[test], fmt, args);
    va_end(args);
    xSemaphoreGive(lock);
    if (status != Status::Running) printf("[%s] %s: %s\n", word(status), kName[test], details[test]);
    showResultsOnLeds();
}

size_t reportText(char* out, size_t cap) {
    size_t n = snprintf(out, cap, "C5 lap timer board test\n\n");
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < kTestCount && n < cap; ++i)
        n += snprintf(out + n, cap - n, "LED %2d  [%s] %-13s %s\n", i + 1, word(statuses[i]), kName[i], details[i]);
    xSemaphoreGive(lock);
    if (n < cap) {
        n += snprintf(out + n, cap - n, "\nfirmware: ");
        if (n < cap) n += ota::describe(out + n, cap - n);
    }
    if (n < cap)
        n += snprintf(out + n, cap - n, "\nnow: PoE input %.1f V, up %lld s\n", power::poeVolts(),
                      (long long)(esp_timer_get_time() / 1000000));
    return n < cap ? n : cap - 1;
}

int key() { return readChar(0); }

bool readLine(char* out, size_t cap) {
    size_t n = 0;
    for (;;) {
        int c = readChar(pdMS_TO_TICKS(100));
        if (c < 0) continue;
        if (c == '\n') break;
        if (c == 8 || c == 127) {
            if (n) --n, printf("\b \b");
        } else if (c >= 32 && n + 1 < cap) {
            out[n++] = (char)c;
            putchar(c);
        }
        fflush(stdout);
    }
    out[n] = 0;
    printf("\n");
    return n > 0;
}

bool askYesNo(const char* question) {
    char line[8];
    for (;;) {
        printf("%s (y/n) ", question);
        fflush(stdout);
        readLine(line, sizeof line);
        if (line[0] == 'y' || line[0] == 'Y') return true;
        if (line[0] == 'n' || line[0] == 'N') return false;
    }
}

}  // namespace app

using app::Status;

namespace {

void testChip() {
    esp_chip_info_t info;
    esp_chip_info(&info);
    uint32_t flash = 0;
    esp_flash_get_size(nullptr, &flash);
    bool good = info.model == CHIP_ESP32C5 && flash == 4 * 1024 * 1024;
    app::report(app::kChip, good ? Status::Pass : Status::Warn, "ESP32-C5 rev %d.%d, %u MB flash, reset reason %d",
                info.revision / 100, info.revision % 100, (unsigned)(flash >> 20), (int)esp_reset_reason());
}

void testLeds() {
    app::report(app::kLeds, Status::Running);
    static const uint8_t kColours[4][3] = {{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}};
    static const char* const kNames[4] = {"red", "green", "blue", "white"};
    for (int i = 0; i < 4; ++i) {
        printf("all %s\n", kNames[i]);
        leds::fill(kColours[i][0], kColours[i][1], kColours[i][2]);
        leds::show();
        app::sleepMs(1200);
    }
    printf("one at a time, LED 1 to %d\n", board::kLedCount);
    for (int i = 0; i < board::kLedCount; ++i) {
        leds::fill(0, 0, 0);
        leds::set(i, 255, 255, 255);
        leds::show();
        app::sleepMs(300);
    }
    bool ok = app::askYesNo("Did every LED show red, green, blue, white and light in turn?");
    app::report(app::kLeds, ok ? Status::Pass : Status::Fail, ok ? "confirmed by eye" : "reported wrong");
}

void testBuzzer() {
    app::report(app::kBuzzer, Status::Running);
    buzzer::beep(2000, 200);
    buzzer::beep(2700, 200);
    buzzer::beep(3400, 200);
    bool ok = app::askYesNo("Did you hear three rising beeps?");
    app::report(app::kBuzzer, ok ? Status::Pass : Status::Fail, ok ? "confirmed by ear" : "not heard");
}

// Everything that needs no action. Nothing here transmits on 2.4 GHz.
void automatic() {
    testChip();
    power::testCharger();
    power::testPower();
    lora::testReceive();
    rf::test();
    gps::testUart();
    gps::testPps(5);
    eth::test();
}

void transmitWithConfirmation() {
    char line[24];
    printf("2.4 GHz transmit test. Connect an antenna to RF1 first.\n"
           "Type antenna and press Enter to transmit, or just Enter to skip: ");
    fflush(stdout);
    app::readLine(line, sizeof line);
    if (strcmp(line, "antenna") == 0) lora::testTransmit(sx::kMinTxDbm, 5);
    else printf("skipped, nothing transmitted\n");
}

void guided() {
    automatic();
    testLeds();
    testBuzzer();
    transmitWithConfirmation();
    if (app::askYesNo("Test the 5.8 GHz receiver with a VTX?")) rf::vtx(0, 60);
    if (app::askYesNo("Test lap detection with a quad on 5800 MHz?")) rf::lap(5800, 120, 0);
    if (app::askYesNo("Measure the GPS pulse for 60 s? (needs a satellite fix)")) gps::testPps(60);
}

void help() {
    printf("\nCommands:\n"
           "  guided                  every test, step by step\n"
           "  auto                    every test that needs no action\n"
           "  report                  show the results\n"
           "  chip  charger  power  leds  buzzer  gps  eth  rf\n"
           "  pps [seconds]           GPS pulse against the timer clock\n"
           "  lora                    2.4 GHz receive check (does not transmit)\n"
           "  lora-tx antenna [dbm] [packets]   transmit; antenna on RF1 required\n"
           "                          dbm %d to %d into the amplifier, default %d\n"
           "  lora-listen [seconds]   receive packets from a second board\n"
           "  vtx [MHz] [seconds]     5.8 GHz signal check, default all Raceband\n"
           "  lap [MHz] [seconds] [threshold]   pass detection, default 5800\n"
           "  reboot\n",
           sx::kMinTxDbm, sx::kMaxTxDbm, sx::kMinTxDbm);
}

bool frequencyOk(int mhz) {
    if (mhz >= 5180 && mhz <= 5917) return true;
    printf("frequency must be 5180 to 5917 MHz\n");
    return false;
}

void run(char* line) {
    char* word[5] = {};
    int n = 0;
    for (char* p = strtok(line, " "); p && n < 5; p = strtok(nullptr, " ")) word[n++] = p;
    if (!n) return;
    // A word that is not a number gives the default, never zero.
    auto number = [&](int i, int fallback) {
        if (i >= n) return fallback;
        char* end = nullptr;
        long v = strtol(word[i], &end, 10);
        return end != word[i] && !*end ? (int)v : fallback;
    };
    const char* c = word[0];
    if (!strcmp(c, "guided")) guided();
    else if (!strcmp(c, "auto")) automatic();
    else if (!strcmp(c, "report")) {
        if (char* text = (char*)malloc(app::kReportSize)) {
            app::reportText(text, app::kReportSize);
            printf("%s", text);
            free(text);
        }
    } else if (!strcmp(c, "chip")) testChip();
    else if (!strcmp(c, "charger")) power::testCharger();
    else if (!strcmp(c, "power")) power::testPower();
    else if (!strcmp(c, "leds")) testLeds();
    else if (!strcmp(c, "buzzer")) testBuzzer();
    else if (!strcmp(c, "gps")) gps::testUart();
    else if (!strcmp(c, "pps")) gps::testPps(number(1, 30));
    else if (!strcmp(c, "eth")) eth::test();
    else if (!strcmp(c, "lora")) lora::testReceive();
    else if (!strcmp(c, "lora-tx")) {
        if (n < 2 || strcmp(word[1], "antenna")) printf("usage: lora-tx antenna [dbm] [packets]\n");
        else lora::testTransmit(number(2, sx::kMinTxDbm), number(3, 5));
    } else if (!strcmp(c, "lora-listen")) lora::listen(number(1, 60));
    else if (!strcmp(c, "rf")) rf::test();
    else if (!strcmp(c, "vtx")) {
        int mhz = number(1, 0);
        if (!mhz || frequencyOk(mhz)) rf::vtx(mhz, number(2, 60));
    } else if (!strcmp(c, "lap")) {
        int mhz = number(1, 5800);
        if (frequencyOk(mhz)) rf::lap(mhz, number(2, 120), number(3, 0));
    } else if (!strcmp(c, "reboot")) esp_restart();
    else help();
}

}  // namespace

extern "C" void app_main(void) {
    lora::begin();   // first: 2.4 GHz front end off, radio reset

    usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    usb_serial_jtag_vfs_use_driver();
    setvbuf(stdout, nullptr, _IONBF, 0);
    app::lock = xSemaphoreCreateMutex();

    leds::begin();
    buzzer::begin();
    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    spi_bus_config_t bus = {};
    bus.sclk_io_num = board::kSpiSck;
    bus.mosi_io_num = board::kSpiMosi;
    bus.miso_io_num = board::kSpiMiso;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    power::begin();
    gps::begin();
    eth::begin();

    buzzer::beep(2700, 80);
    char version[128];
    ota::describe(version, sizeof version);
    printf("\nC5 lap timer board test (%s).\nRunning the automatic checks...\n", version);
    automatic();
    help();

    char line[96];
    for (;;) {
        printf("> ");
        app::readLine(line, sizeof line);
        run(line);
    }
}
