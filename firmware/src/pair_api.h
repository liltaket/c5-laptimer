// /api/pair on the timer's own page: whether it is paired, and opening it to
// another base station or forgetting the pair (keeper.h).
//   GET   {"ok":true,"state":"unpaired|paired|damaged","id":"1A2B3C4D","khz":2482600,
//          "open_s":0,"look":"none|open|row|tried","row":["red",...] or null,"erased":false}
//         look: what the lights show; erased: the settings were lost at a
//         start, and a pair with them
//   POST  do=open (for two minutes) | close | forget
#pragma once

#include "esp_http_server.h"

namespace pairapi {
void registerHandlers(httpd_handle_t server);
}
