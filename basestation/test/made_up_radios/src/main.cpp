// Eight radios that do not exist tell their channels (made_up_radios.h), for
// measuring what the base station hears. Orders over the board's USB port, one
// a line:
//
//   send <radios> <news a minute> <gap> <seconds>
//          radios 1-8, taking turns; news 1-600 a minute in all, each told
//          three times with gap ms (0-1000) between; for 1-1800 s
//   broken <the same four>   one byte of each message is wrong
//   busy <the same four>     R1 also says 50 other things a second, as a radio
//          with telemetry or head tracking does
//   stop
//   state
//
// It answers with a line each. Nothing is sent before a "send", a "broken" or a
// "busy", and it stops by itself when the time is over: the Wi-Fi radio is on
// only in between. Each packet has a line, "packet <ms> R<n> <news> <1-3>", and
// at the end each radio one with what it has sent. The other things of a
// "busy" have only that. The addresses are never printed. Nothing is written
// to the flash.
//
// Nobody answers these addresses, so the chip sends each packet several times
// by itself. A pilot's goggles do answer, and then it is sent once: that is
// what "first" of the base station's count is for.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <atomic>

#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/uart_ll.h"
#include "made_up_radios.h"

namespace {

constexpr uint8_t kChannel = 1;
// At most 17 dBm from the chip, as the base station's own (goggle_radio.cpp). In quarter dBm.
constexpr int8_t kMaxPower = 17 * 4;
constexpr uint32_t kSentMs = 100;
// Low: the ceramic antenna. The connector has the 5.8 GHz one, which must get nothing to send.
constexpr gpio_num_t kAntenna = GPIO_NUM_26;

struct Order {
    bool broken, busy;
    unsigned radios, perMinute, gapMs, seconds;
};

SemaphoreHandle_t done;
std::atomic<bool> stopping, sending;
QueueHandle_t orders;

uint32_t nowMs() { return (uint32_t)(esp_timer_get_time() / 1000); }

// Why not, or null. The antenna is read back: it is wrong once, not each time.
const char* start() {
    if (gpio_get_level(kAntenna)) return "the antenna switch is on the connector";
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = 0;
    uint8_t first[6];
    madeUp::uid(0, first);
    if (esp_wifi_init(&cfg) != ESP_OK || esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK || esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK ||
        esp_wifi_set_mac(WIFI_IF_STA, first) != ESP_OK || esp_wifi_start() != ESP_OK)
        return "the Wi-Fi radio did not start";
    int8_t power;
    if (esp_wifi_set_max_tx_power(kMaxPower) != ESP_OK || esp_wifi_get_max_tx_power(&power) != ESP_OK || power > kMaxPower)
        return "the power could not be limited";
    uint8_t channel;
    wifi_second_chan_t second;
    if (esp_wifi_set_band_mode(WIFI_BAND_MODE_2G_ONLY) != ESP_OK || esp_wifi_set_channel(kChannel, WIFI_SECOND_CHAN_NONE) != ESP_OK ||
        esp_wifi_get_channel(&channel, &second) != ESP_OK || channel != kChannel)
        return "the channel could not be set";
    if (esp_now_init() != ESP_OK || esp_now_register_send_cb([](const esp_now_send_info_t*, esp_now_send_status_t) { xSemaphoreGive(done); }) != ESP_OK)
        return "ESP-NOW did not start";
    printf("on: channel %u, at most %d.%02u dBm, ceramic antenna\n", channel, power / 4, (unsigned)(power % 4) * 25);
    return nullptr;
}

void end() {
    esp_now_deinit();
    esp_wifi_stop();
    esp_wifi_deinit();
}

// message: madeUp::kMessage.
const char* sendAs(unsigned radio, const uint8_t* message) {
    uint8_t uid[6];
    madeUp::uid(radio, uid);
    if (esp_wifi_set_mac(WIFI_IF_STA, uid) != ESP_OK) return "the address could not be set";
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, uid, 6);
    peer.channel = 0;
    peer.ifidx = WIFI_IF_STA;
    if (esp_now_add_peer(&peer) != ESP_OK) return "no room for the receiver";
    xSemaphoreTake(done, 0);
    const char* why = nullptr;
    if (esp_now_send(uid, message, madeUp::kMessage) != ESP_OK) why = "a packet was not taken";
    else if (!xSemaphoreTake(done, pdMS_TO_TICKS(kSentMs))) why = "a packet was not sent";
    esp_now_del_peer(uid);
    return why;
}

const char* tell(unsigned radio, uint16_t number, bool broken) {
    uint8_t message[madeUp::kMessage];
    madeUp::message(radio, number, message);
    if (broken) message[number % sizeof message] ^= 0x10;
    return sendAs(radio, message);
}

void run(const Order& o) {
    uint32_t packets[madeUp::kRadios] = {}, news[madeUp::kRadios] = {}, said = 0;
    const char* why = start();
    const int64_t from = esp_timer_get_time(), until = from + (int64_t)o.seconds * 1000000;
    int64_t talkAt = from;
    // Until then, or the end. What is late is not made up for: no bursts.
    auto wait = [&](int64_t then) {
        for (int64_t now; !why && !stopping && (now = esp_timer_get_time()) < then && now < until;) {
            if (!o.busy || now < talkAt) {
                vTaskDelay(1);
                continue;
            }
            uint8_t message[madeUp::kMessage];
            madeUp::talk(said, message);
            why = sendAs(madeUp::kTalker, message);
            if (!why) ++said;
            talkAt = now + madeUp::kTalkEveryMs * 1000;
        }
    };
    for (uint32_t i = 0; !why && !stopping; ++i) {
        wait(from + (int64_t)i * 60000000 / o.perMinute);
        if (why || stopping || esp_timer_get_time() >= until) break;
        const unsigned radio = i % o.radios;
        const uint16_t number = (uint16_t)(i / o.radios);
        ++news[radio];
        for (unsigned t = 0; !why && t < madeUp::kTimes && !stopping; ++t) {
            if (t) wait(esp_timer_get_time() + o.gapMs * 1000);
            if (why || stopping) break;
            const uint32_t ms = nowMs();
            why = tell(radio, number, o.broken);
            if (why) break;
            ++packets[radio];
            printf("packet %lu R%u %u %u\n", (unsigned long)ms, radio + 1, number, t + 1);
        }
    }
    end();
    for (unsigned r = 0; r < o.radios; ++r) printf("sent R%u: packets %lu, news %lu\n", r + 1, (unsigned long)packets[r], (unsigned long)news[r]);
    if (o.busy) printf("sent R%u: %lu other things\n", madeUp::kTalker + 1, (unsigned long)said);
    printf("off at %lu: %s\n", (unsigned long)nowMs(), why ? why : stopping ? "stopped" : "the time is over");
}

void sender(void*) {
    for (Order o;;) {
        xQueueReceive(orders, &o, portMAX_DELAY);
        run(o);
        sending = false;
    }
}

void obey(const char* line) {
    Order o = {};
    char what[8], more;
    if (!strcmp(line, "stop")) {
        stopping = true;
        printf(sending ? "stopping\n" : "nothing is being sent\n");
    } else if (!strcmp(line, "state")) {
        printf("%s, %lu ms since the start, antenna %s\n", sending ? "sending" : "off", (unsigned long)nowMs(),
               gpio_get_level(kAntenna) ? "CONNECTOR" : "ceramic");
    } else if (sscanf(line, "%7s %u %u %u %u %c", what, &o.radios, &o.perMinute, &o.gapMs, &o.seconds, &more) == 5 &&
               (!strcmp(what, "send") || !strcmp(what, "broken") || !strcmp(what, "busy")) && o.radios >= 1 && o.radios <= madeUp::kRadios && o.perMinute >= 1 &&
               o.perMinute <= 600 && o.gapMs <= 1000 && o.seconds >= 1 && o.seconds <= 1800) {
        if (sending) {
            printf("already sending: stop first\n");
            return;
        }
        if ((madeUp::kTimes - 1) * o.gapMs * o.perMinute > 60000) {
            printf("so many news a minute do not fit with that gap\n");
            return;
        }
        o.broken = !strcmp(what, "broken");
        o.busy = !strcmp(what, "busy");
        stopping = false;
        sending = true;
        printf("%s: %u radios, %u news a minute, %u ms between, %u s\n", what, o.radios, o.perMinute, o.gapMs, o.seconds);
        xQueueSend(orders, &o, portMAX_DELAY);
    } else {
        printf("not an order: send|broken|busy <radios 1-8> <news a minute 1-600> <gap ms 0-1000> <seconds 1-1800>, stop, state\n");
    }
}

}  // namespace

extern "C" void app_main(void) {
    gpio_set_level(kAntenna, 0);   // before anything else
    // As the timer's main.cpp: without UART0's clock the ROM waits for ever after a reset over USB.
    uart_ll_sclk_enable(&UART0);
    gpio_config_t c = {};
    c.pin_bit_mask = 1ULL << kAntenna;
    c.mode = GPIO_MODE_INPUT_OUTPUT;
    ESP_ERROR_CHECK(gpio_config(&c));

    usb_serial_jtag_driver_config_t usb = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    usb.tx_buffer_size = 4096;
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    usb_serial_jtag_vfs_use_driver();
    setvbuf(stdout, nullptr, _IOLBF, 256);

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    done = xSemaphoreCreateBinary();
    orders = xQueueCreate(1, sizeof(Order));
    if (!done || !orders || xTaskCreate(sender, "sender", 4096, nullptr, 5, nullptr) != pdPASS) abort();
    printf("made-up radios: off\n");

    char line[64];
    size_t n = 0;
    bool tooLong = false;
    for (char ch;;) {
        if (usb_serial_jtag_read_bytes(&ch, 1, portMAX_DELAY) != 1) continue;
        if (ch != '\n' && ch != '\r') {
            if (n < sizeof line - 1) line[n++] = ch;
            else tooLong = true;
            continue;
        }
        line[n] = 0;
        if (n) obey(tooLong ? "" : line);
        n = 0;
        tooLong = false;
    }
}
