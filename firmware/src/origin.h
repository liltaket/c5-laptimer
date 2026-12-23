// Where a request that changes something comes from. A browser names the
// page's site in Origin with every POST. Another site open in the same
// browser could otherwise send this device commands. No Origin: not a
// browser (curl, a script), which nobody else's page can use.
//
// A site can point its own name at this device's address, and then its page
// is as good as this one's by Origin and Host alone. So the name must be one
// that nobody can own on the internet: an address, localhost, one without a
// dot, or one ending in .local.
//
// No ESP-IDF here: test/test_keeper.cpp; the base station builds it too.
#pragma once

#include <string.h>
#include <strings.h>

namespace origin {
// host: the request's own Host header. Null or empty: not there.
inline bool ours(const char* host) {
    if (*host == '[') return true;   // IPv6
    const size_t n = strcspn(host, ":");
    if (!n) return false;
    if (strspn(host, "0123456789.") == n || !memchr(host, '.', n)) return true;
    return n > 6 && !strncasecmp(host + n - 6, ".local", 6);
}
inline bool allowed(const char* from, const char* host) {
    if (!from || !*from) return true;
    const char* at = strstr(from, "://");
    return at && host && ours(host) && !strcasecmp(at + 3, host);
}
constexpr char kRefused[] = "{\"ok\":false,\"error\":\"sent by a page of another site: open this one by its address or its .local name\"}";
}  // namespace origin
