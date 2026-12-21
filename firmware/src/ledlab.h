// The LED lab page and its API (ledlab.cpp).
#pragma once

#include "esp_http_server.h"

namespace ledlab {
// Three URI handlers on the board's web server.
void registerHandlers(httpd_handle_t server);
}  // namespace ledlab
