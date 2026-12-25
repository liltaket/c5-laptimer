// What a page's handlers use of ESP-IDF's web server, for test_pair_page.cpp:
// run.sh makes the headers they include this one. One request at a time.
#pragma once

#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include <map>
#include <string>
#include <utility>

#include "esp_idf_stub.h"

#define ESP_FAIL -1
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_HTTPD_RESULT_TRUNC 0xb003
#define HTTPD_RESP_USE_STRLEN -1
enum httpd_method_t { HTTP_GET, HTTP_POST };
struct httpd_req_t {
    void* user_ctx = nullptr;
    int fd = -1;
    size_t content_len = 0;
    httpd_method_t method = HTTP_GET;
    std::map<std::string, std::string> headers, answered;
    std::string body, status = "200 OK", answer;
    size_t read = 0;
};
struct httpd_uri_t {
    const char* uri;
    httpd_method_t method;
    esp_err_t (*handler)(httpd_req_t*);
    void* user_ctx;
};
inline std::map<std::pair<std::string, httpd_method_t>, httpd_uri_t>& httpHandlers() {
    static std::map<std::pair<std::string, httpd_method_t>, httpd_uri_t> all;
    return all;
}
inline esp_err_t httpd_register_uri_handler(httpd_handle_t, const httpd_uri_t* u) { return httpHandlers()[{u->uri, u->method}] = *u, ESP_OK; }
inline esp_err_t httpd_req_get_hdr_value_str(httpd_req_t* r, const char* name, char* out, size_t size) {
    const auto h = r->headers.find(name);
    if (h == r->headers.end()) return ESP_ERR_NOT_FOUND;
    snprintf(out, size, "%s", h->second.c_str());
    return h->second.size() < size ? ESP_OK : ESP_ERR_HTTPD_RESULT_TRUNC;
}
inline int httpd_req_recv(httpd_req_t* r, char* out, size_t n) {   // a few bytes at a time
    n = n < 3 ? n : 3;
    if (n > r->body.size() - r->read) n = r->body.size() - r->read;
    memcpy(out, r->body.data() + r->read, n);
    r->read += n;
    return (int)n;
}
inline esp_err_t httpd_resp_set_status(httpd_req_t* r, const char* s) { return r->status = s, ESP_OK; }
inline esp_err_t httpd_resp_set_type(httpd_req_t* r, const char* s) { return r->answered["Content-Type"] = s, ESP_OK; }
inline esp_err_t httpd_resp_set_hdr(httpd_req_t* r, const char* k, const char* v) { return r->answered[k] = v, ESP_OK; }
inline esp_err_t httpd_resp_send(httpd_req_t* r, const char* s, int n) { return n < 0 ? r->answer = s : r->answer.assign(s, (size_t)n), ESP_OK; }
inline esp_err_t (*onChunk)(httpd_req_t*, const char*) = nullptr;   // sees each before it goes
inline esp_err_t httpd_resp_send_chunk(httpd_req_t* r, const char* s, int n) {
    if (onChunk) if (const esp_err_t e = onChunk(r, s)) return e;
    if (s) r->answer.append(s, n < 0 ? strlen(s) : (size_t)n);
    return ESP_OK;
}
inline int httpd_req_to_sockfd(httpd_req_t* r) { return r->fd; }
