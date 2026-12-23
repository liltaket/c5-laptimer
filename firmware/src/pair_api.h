// /api/pair on the timer's own page: whether it is paired, and forgetting the
// pair, once its base station has unlocked it (keeper.h).
//   GET   {"ok":true,"state":"unpaired|paired|damaged","id":"1A2B3C4D","owner":"","khz":2482600,
//          "open_s":0,"unlocked_s":0,"look":"none|open|row|tried","row":["red",...] or null,"row_s":0,"erased":false}
//         open_s: how long it can still be paired; unlocked_s: how long this
//         page may forget the pair and install firmware (also when it is
//         unpaired or damaged); look: what the lights show; erased: the
//         settings were lost at a start, and a pair with them
//   POST  do=forget
#pragma once

#include "esp_http_server.h"

namespace pairapi {
void registerHandlers(httpd_handle_t server);
}
