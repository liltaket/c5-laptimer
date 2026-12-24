// Registers a page or an API call with the web server. A POST sent by
// another site's page is refused (origin.h).
#pragma once

#include "esp_http_server.h"

namespace webhandler {
void add(httpd_handle_t server, const char* uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t*));

// Ends an answer sent in chunks. Without this TCP keeps its last part until
// the browser has confirmed the one before: 40 ms or more for each answer
// when they are asked for one after another.
esp_err_t end(httpd_req_t* req);
}
