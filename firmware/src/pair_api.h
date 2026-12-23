// /api/pair on the timer's own page: whose it is, who borrows it, and what
// whoever has the timer may do about it (keeper.h).
//   GET   {"ok":true,"state":"unpaired|paired|damaged","id":"1A2B3C4D","owner":"","kept":false,"lent":null or {"to":""},
//          "khz":2482600,"open_s":0,"look":"none|open|row|tried","row":["red",...] or null,"row_s":0,"made":0,"erased":false}
//         kept: the page can no longer remove the owner; open_s: how long a
//         pairing may still follow do=open; row_s: how long the row is still
//         to be compared; look: what the lights show, tried: an exchange
//         ended without a pair just now; made: pairs since the start, one
//         more when a row became one; erased: the settings were lost at a
//         start, and a pair with them
//   POST  do=open     for ten minutes and one pairing: the first owner, or
//                     somebody who borrows it in place of the one before
//         do=close    not any more
//         do=keep     its owner stays: do=remove no longer works on them
//         do=remove   the owner, and with them a borrower
#pragma once

#include "esp_http_server.h"

namespace pairapi {
void registerHandlers(httpd_handle_t server);
}
