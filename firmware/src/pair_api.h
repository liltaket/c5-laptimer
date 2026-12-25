// /api/pair on the timer's own page: whose it is, and who uses it (keeper.h).
//   GET   {"ok":true,"state":"unpaired|paired|damaged","id":"1A2B3C4D","owner":"","guest":null or {"by":""},
//          "khz":2482600,"look":"none|row|tried","row":["red",...] or null,"row_s":0,"made":0,"erased":false}
//         row_s: how long the row is still to be compared; look: what the
//         lights show, tried: an exchange ended without a pair just now;
//         made: pairs since the start, one more when a row became one;
//         erased: the settings were lost at a start, and a pair with them
//   POST  do=remove   the owner, and with them a guest
#pragma once

#include "esp_http_server.h"

namespace pairapi {
void registerHandlers(httpd_handle_t server);
}
