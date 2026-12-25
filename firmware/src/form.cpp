#include "form.h"

#include <stdlib.h>
#include <string.h>

namespace form {

namespace {

// The value of key, up to the next &. Null: absent.
const char* valueOf(const char* form, const char* key) {
    const size_t k = strlen(key);
    for (const char* p = form; p; p = strchr(p, '&'), p = p ? p + 1 : p)
        if (!strncmp(p, key, k) && p[k] == '=') return p + k + 1;
    return nullptr;
}

}  // namespace

bool has(const char* form, const char* key) { return valueOf(form, key); }

bool text(const char* form, const char* key, char* out, size_t cap) {
    const char* v = valueOf(form, key);
    const size_t n = v ? strcspn(v, "&") : 0;
    if (!v || n >= cap) return false;
    memcpy(out, v, n);
    out[n] = 0;
    return true;
}

bool integer(const char* form, const char* key, long* out) {
    char t[16];
    if (!text(form, key, t, sizeof t) || !t[0]) return false;
    char* end;
    long v = strtol(t, &end, 10);
    if (*end) return false;
    *out = v;
    return true;
}

}  // namespace form
