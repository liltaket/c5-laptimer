// Where a request that changes something comes from. A browser names the
// page's site in Origin with every POST. Another site open in the same
// browser could otherwise send this device commands. No Origin: not a
// browser (curl, a script), which nobody else's page can use.
//
// No ESP-IDF here: test/test_keeper.cpp; the base station builds it too.
#pragma once

#include <string.h>
#include <strings.h>

namespace origin {
// host: the request's own Host header. Null or empty: not there.
inline bool allowed(const char* from, const char* host) {
    if (!from || !*from) return true;
    const char* at = strstr(from, "://");
    return at && host && *host && !strcasecmp(at + 3, host);
}
constexpr char kRefused[] = "{\"ok\":false,\"error\":\"sent by a page of another site\"}";
}  // namespace origin
