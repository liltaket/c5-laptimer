// Firmware update over Ethernet: POST the firmware.bin to /update.
//
// The flash has two app slots. The new image goes into the slot that is not
// running, is checked (header, chip, SHA-256) and only then made the boot
// slot. With rollback on, the bootloader starts it once on trial: it is kept
// only if it gets back on the network (confirm()), otherwise the next reset
// returns to the old image.
#include <stdio.h>
#include <stdlib.h>

#include "app.h"
#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"

namespace ota {
namespace {

constexpr size_t kChunk = 4096;
constexpr int kMaxTimeouts = 5;   // each is the server's receive timeout

const char kPage[] =
    "<!doctype html><meta charset=utf-8><title>C5 lap timer update</title>"
    "<h1>Firmware update</h1>"
    "<p>Pick <code>firmware.bin</code> (not the .elf). The board restarts when done."
    "<p><input type=file id=f accept=.bin> <button onclick=go()>Upload</button>"
    "<pre id=o></pre><script>"
    "async function go(){const f=document.getElementById('f').files[0],o=document.getElementById('o');"
    "if(!f)return;o.textContent='uploading '+f.size+' bytes...';"
    "try{const r=await fetch('/update',{method:'POST',body:f});o.textContent=await r.text();}"
    "catch(e){o.textContent='failed: '+e;}}"
    "</script>";

esp_err_t reply(httpd_req_t* req, const char* status, const char* text) {
    printf("Ethernet update: %s\n", text);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(req, text);
}

void restart(void*) { esp_restart(); }

esp_err_t page(httpd_req_t* req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, kPage, sizeof kPage - 1);
}

esp_err_t upload(httpd_req_t* req) {
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    if (!slot) return reply(req, "500 Internal Server Error", "no second app slot: flash once over USB first\n");
    size_t total = req->content_len;
    if (total == 0) return reply(req, "400 Bad Request", "empty upload\n");
    if (total > slot->size) return reply(req, "413 Payload Too Large", "image larger than the app slot\n");

    printf("\nEthernet update: receiving %u bytes into %s\n", (unsigned)total, slot->label);
    char* buf = (char*)malloc(kChunk);
    if (!buf) return reply(req, "500 Internal Server Error", "out of memory\n");
    esp_ota_handle_t ota = 0;
    esp_err_t err = esp_ota_begin(slot, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    if (err != ESP_OK) {
        free(buf);
        return reply(req, "500 Internal Server Error", "could not start the update\n");
    }
    size_t left = total;
    int timeouts = 0;
    const char* problem = nullptr;
    while (left && !problem) {
        int n = httpd_req_recv(req, buf, left < kChunk ? left : kChunk);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts <= kMaxTimeouts) continue;
        if (n <= 0) {
            problem = "upload interrupted\n";
        } else if (esp_ota_write(ota, buf, n) != ESP_OK) {
            // The first write checks the image header.
            problem = left == total ? "not an ESP32 app image (send firmware.bin)\n" : "flash write failed\n";
        } else {
            left -= n;
        }
    }
    free(buf);
    if (problem) {
        esp_ota_abort(ota);
        return reply(req, "400 Bad Request", problem);
    }
    // Checks the whole image, including that it is built for this chip.
    if (esp_ota_end(ota) != ESP_OK)
        return reply(req, "400 Bad Request", "image check failed (wrong chip or damaged file)\n");
    if (esp_ota_set_boot_partition(slot) != ESP_OK)
        return reply(req, "500 Internal Server Error", "could not select the new image\n");

    esp_app_desc_t desc = {};
    esp_ota_get_partition_description(slot, &desc);
    char text[160];
    snprintf(text, sizeof text,
             "OK: %s %s (%s %s) written to %s, restarting. It is kept only if it gets back on the network.\n",
             desc.project_name, desc.version, desc.date, desc.time, slot->label);
    esp_err_t sent = reply(req, "200 OK", text);
    // Restart after the reply has left.
    static esp_timer_handle_t timer;
    esp_timer_create_args_t args = {};
    args.callback = restart;
    args.name = "ota_restart";
    if (!timer) esp_timer_create(&args, &timer);
    esp_timer_start_once(timer, 1000 * 1000);
    return sent;
}

}  // namespace

void addHandlers(httpd_handle_t server) {
    httpd_uri_t get = {};
    get.uri = "/update";
    get.method = HTTP_GET;
    get.handler = page;
    httpd_register_uri_handler(server, &get);
    httpd_uri_t post = {};
    post.uri = "/update";
    post.method = HTTP_POST;
    post.handler = upload;
    httpd_register_uri_handler(server, &post);
}

void confirm() {
    esp_ota_img_states_t state;
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK)
            printf("Ethernet update: new firmware is back on the network, kept\n");
    }
}

size_t describe(char* out, size_t cap) {
    const esp_app_desc_t* d = esp_app_get_description();
    const esp_partition_t* running = esp_ota_get_running_partition();
    return snprintf(out, cap, "%s %s, built %s %s, running from %s", d->project_name, d->version, d->date, d->time,
                    running ? running->label : "?");
}

}  // namespace ota
