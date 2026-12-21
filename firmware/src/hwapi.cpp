// GET /api/hw: the board's peripherals as JSON (shape in hw_json.cpp).
// POST /api/hw/test: a self-test of the buzzer, the LEDs or the LoRa
// transmitter.
#include "hwapi.h"

#include <stdio.h>
#include <string.h>

#include "c5lt.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif_ip_addr.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gps.h"
#include "hw_json.h"
#include "leds.h"
#include "lora.h"
#include "power.h"
#include "saving.h"
#include "timing.h"

namespace hwapi {
namespace {

const char* kTag = "hwapi";

// Samples per second over the time since the last request (the page polls),
// or a fresh 200 ms if that is too short or too old.
bool scanRate(uint32_t* perS) {
    static uint32_t lastCount;
    static int64_t lastUs;
    uint32_t count = timing::sampleCount();
    int64_t now = esp_timer_get_time();
    int64_t dt = now - lastUs;
    if (!lastUs || dt < 200000 || dt > 30000000) {
        lastCount = count;
        lastUs = now;
        vTaskDelay(pdMS_TO_TICKS(200));
        count = timing::sampleCount();
        now = esp_timer_get_time();
        dt = now - lastUs;
    }
    if (dt <= 0) return false;
    *perS = (uint32_t)((uint64_t)(count - lastCount) * 1000000u / (uint64_t)dt);
    lastCount = count;
    lastUs = now;
    return true;
}

void collect(hw::Snapshot& s) {
    power::snapshot(s.power);
    s.saving = saving::get();
    gps::snapshot(s.gps);
    lora::snapshot(s.lora);

    int speed = 0, drops = 0;
    uint32_t ip = 0;
    bool direct = false;
    if (eth::linkInfo(&speed, &ip, &direct, &drops)) s.eth.speed.set(speed);
    if (ip) {
        esp_ip4_addr_t a = {ip};
        snprintf(s.eth.ip, sizeof s.eth.ip, IPSTR, IP2STR(&a));
    }
    s.eth.direct = direct;
    s.eth.linkDrops = drops;
    static_assert(sizeof s.eth.name >= netname::kMaxName + 1, "room for the name");
    netname::get(s.eth.name);

    s.sys.upS = (uint32_t)(esp_timer_get_time() / 1000000);
    s.sys.heap = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT);
    s.sys.heapMin = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
    s.sys.heapDmaLargest = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_DMA);
    const esp_app_desc_t* d = esp_app_get_description();
    snprintf(s.sys.fw, sizeof s.sys.fw, "%s", d->version);
    snprintf(s.sys.built, sizeof s.sys.built, "%s %s", d->date, d->time);
    esp_app_get_elf_sha256(s.sys.image, sizeof s.sys.image);
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (running) snprintf(s.sys.slot, sizeof s.sys.slot, "%s", running->label);
    s.sys.reset = c5lt::resetReason();
    uint32_t rate;
    if (scanRate(&rate)) s.sys.scanPerS.set(rate);
}

esp_err_t getHw(httpd_req_t* req) {
    hw::Snapshot s;
    collect(s);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    char buf[hw::kPartCap];
    for (int part = 0; part < hw::kParts; ++part) {
        size_t n = hw::formatPart(s, part, buf, sizeof buf);
        // A part that does not fit is a bug: the connection is closed, so
        // the page sees an error rather than cut JSON.
        if (!n || httpd_resp_send_chunk(req, buf, n) != ESP_OK) return ESP_FAIL;
    }
    return httpd_resp_send_chunk(req, nullptr, 0);
}

esp_err_t reply(httpd_req_t* req, const char* status, const char* json) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, json);
}

esp_err_t postTest(httpd_req_t* req) {
    char body[64];
    size_t total = req->content_len, got = 0;
    if (total >= sizeof body) return reply(req, "400 Bad Request", "{\"ok\":false,\"error\":\"bad request\"}");
    // A client that stops sending gives up the web server after a few
    // receive timeouts instead of holding its only task for good.
    int timeouts = 0;
    while (got < total) {
        int n = httpd_req_recv(req, body + got, total - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts <= 3) continue;
        if (n <= 0) return ESP_FAIL;
        got += (size_t)n;
    }
    hw::Test what = hw::parseTest(body, got);
    char out[96];
    switch (what) {
        case hw::Test::Buzzer:
        case hw::Test::Leds:
            if (what == hw::Test::Buzzer) leds::selfTestBuzzer();
            else leds::selfTestLeds();
            return reply(req, "200 OK", "{\"ok\":true}");
        case hw::Test::LoraTx: {
            lora::TxTest t = lora::txTest();
            if (t.ok) {
                snprintf(out, sizeof out, "{\"ok\":true,\"sent\":%d,\"tx_done\":%d}", t.sent, t.txDone);
                return reply(req, "200 OK", out);
            }
            // Errors are the driver's fixed texts: no quotes to escape.
            snprintf(out, sizeof out, "{\"ok\":false,\"sent\":%d,\"tx_done\":%d,\"error\":\"%s\"}", t.sent, t.txDone,
                     t.error ? t.error : "failed");
            return reply(req, "500 Internal Server Error", out);
        }
        default:
            return reply(req, "400 Bad Request",
                         "{\"ok\":false,\"error\":\"what must be buzzer, leds or lora_tx\"}");
    }
}

void add(httpd_handle_t server, const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*)) {
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = method;
    u.handler = handler;
    if (httpd_register_uri_handler(server, &u) != ESP_OK) ESP_LOGE(kTag, "cannot register %s", uri);
}

}  // namespace

void registerHandlers(httpd_handle_t server) {
    add(server, "/api/hw", HTTP_GET, getHw);
    add(server, "/api/hw/test", HTTP_POST, postTest);
}

}  // namespace hwapi
