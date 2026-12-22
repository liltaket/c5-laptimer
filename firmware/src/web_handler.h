// Registers a page or an API call with the web server. A POST sent by
// another site's page is refused (origin.h).
#pragma once

#include "esp_http_server.h"

namespace webhandler {
void add(httpd_handle_t server, const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*));
}
