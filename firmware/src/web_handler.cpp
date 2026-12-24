#include "web_handler.h"

#include "esp_log.h"
#include "lwip/sockets.h"
#include "origin.h"

namespace webhandler {
namespace {
// The handler of a POST is in user_ctx.
esp_err_t guarded(httpd_req_t* req) {
    char from[96] = "", host[80] = "";
    const esp_err_t e = httpd_req_get_hdr_value_str(req, "Origin", from, sizeof from);
    if (e != ESP_OK && e != ESP_ERR_NOT_FOUND) from[0] = '?', from[1] = 0;   // too long for any of ours
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof host) != ESP_OK) host[0] = 0;
    if (origin::allowed(from, host)) return ((esp_err_t (*)(httpd_req_t*))req->user_ctx)(req);
    httpd_resp_set_status(req, "403 Forbidden");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, origin::kRefused, sizeof origin::kRefused - 1);
}
}  // namespace

void add(httpd_handle_t server, const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*)) {
    httpd_uri_t u = {};
    u.uri = uri;
    u.method = method;
    u.handler = method == HTTP_POST ? guarded : handler;
    u.user_ctx = (void*)handler;
    if (httpd_register_uri_handler(server, &u) != ESP_OK) ESP_LOGE("web", "cannot register %s", uri);
}

esp_err_t end(httpd_req_t* req) {
    const int fd = httpd_req_to_sockfd(req);
    const auto atOnce = [fd](int on) { return setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on) == 0; };
    if (!atOnce(1)) ESP_LOGW("web", "the end of an answer may wait for the browser");
    const esp_err_t e = httpd_resp_send_chunk(req, nullptr, 0);
    atOnce(0);   // the next answer's small parts are gathered again
    return e;
}
}  // namespace webhandler
