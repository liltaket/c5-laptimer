#include "pair_api.h"

#include <stdio.h>
#include <string.h>

#include "form.h"
#include "lora.h"
#include "pair_esp.h"
#include "web_handler.h"

namespace pairapi {
namespace {

esp_err_t reply(httpd_req_t* req, const char* status, const char* text) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, text, HTTPD_RESP_USE_STRLEN);
}

esp_err_t get(httpd_req_t* req) {
    static const char* const kIs[] = {"unpaired", "paired", "damaged"};
    static const char* const kLook[] = {"none", "open", "row", "tried"};
    lora::Paired p;
    if (!lora::paired(p)) return reply(req, "503 Service Unavailable", "{\"ok\":false,\"error\":\"LoRa not running\"}");
    char row[pairing::kRowText] = "null", out[256];
    if (p.look == pairing::Keeper::Look::Row) pairing::text(p.row, row);
    snprintf(out, sizeof out,
             "{\"ok\":true,\"state\":\"%s\",\"id\":\"%08lX\",\"khz\":%lu,\"open_s\":%lu,\"look\":\"%s\",\"row\":%s,\"erased\":%s}",
             kIs[(unsigned)p.is], (unsigned long)p.id, (unsigned long)p.khz, (unsigned long)((p.openLeftMs + 999) / 1000),
             kLook[(unsigned)p.look], row, pairesp::erased() ? "true" : "false");
    return reply(req, "200 OK", out);
}

esp_err_t post(httpd_req_t* req) {
    char form[32] = "", what[8] = "";
    if (req->content_len < sizeof form) {
        size_t got = 0;
        while (got < req->content_len) {
            const int n = httpd_req_recv(req, form + got, req->content_len - got);
            if (n <= 0) return ESP_FAIL;
            got += (size_t)n;
        }
        form::text(form, "do", what, sizeof what);
    }
    const char* why = !strcmp(what, "open") ? lora::allowPairing(true)
                      : !strcmp(what, "close") ? lora::allowPairing(false)
                      : !strcmp(what, "forget") ? lora::forgetPair()
                                                : "need do=open, close or forget";
    if (!why) return reply(req, "200 OK", "{\"ok\":true}");
    char out[96];
    snprintf(out, sizeof out, "{\"ok\":false,\"error\":\"%s\"}", why);
    return reply(req, "400 Bad Request", out);
}

}  // namespace

void registerHandlers(httpd_handle_t server) {
    webhandler::add(server, "/api/pair", HTTP_GET, get);
    webhandler::add(server, "/api/pair", HTTP_POST, post);
}

}  // namespace pairapi
