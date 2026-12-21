#include "form.h"

#include <stdlib.h>
#include <string.h>

namespace form {

bool text(const char* form, const char* key, char* out, size_t cap) {
    if (!form || !cap) return false;
    size_t k = strlen(key);
    for (const char* p = form; *p;) {
        if (!strncmp(p, key, k) && p[k] == '=') {
            p += k + 1;
            size_t n = strcspn(p, "&");
            if (n >= cap) return false;
            memcpy(out, p, n);
            out[n] = 0;
            return true;
        }
        const char* amp = strchr(p, '&');
        if (!amp) break;
        p = amp + 1;
    }
    return false;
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
