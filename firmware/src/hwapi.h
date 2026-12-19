// GET /api/hw and POST /api/hw/test (hwapi.cpp).
#pragma once

#include <stdint.h>

#include "esp_http_server.h"

namespace hwapi {
// Two URI handlers on the board's web server.
void registerHandlers(httpd_handle_t server);
}  // namespace hwapi

// Read by hwapi.cpp, defined beside the state they read.
namespace eth {
// False while there is no link (speed 0); the address is 0 until there is one.
bool linkInfo(int* speedMbit, uint32_t* ipv4NetworkOrder, bool* direct, int* drops);
}  // namespace eth
namespace nodelink {
uint32_t sampleCount();   // RSSI samples taken since boot, all pilots
}  // namespace nodelink
