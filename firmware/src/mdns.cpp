#include "mdns.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

namespace mdns {
namespace {

constexpr uint16_t kTypeA = 1, kTypeAaaa = 28, kTypeNsec = 47, kTypeAny = 255, kClassIn = 1;
constexpr uint16_t kCacheFlush = 0x8000, kUnicastReply = 0x8000;

// <name>.local as DNS labels.
size_t encodeName(const char* n, uint8_t* out) {
    size_t len = strlen(n), k = 0;
    out[k++] = (uint8_t)len;
    memcpy(out + k, n, len);
    k += len;
    out[k++] = 5;
    memcpy(out + k, "local", 5);
    k += 5;
    out[k++] = 0;
    return k;
}

void put16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }

// A record up to its data; returns its size.
size_t putRecord(uint8_t* out, const char* n, uint16_t type, uint16_t cls, size_t dataSize) {
    const size_t k = encodeName(n, out);
    put16(out + k, type);
    put16(out + k + 2, cls);
    put16(out + k + 4, (uint16_t)(kTtl >> 16));
    put16(out + k + 6, (uint16_t)kTtl);
    put16(out + k + 8, (uint16_t)dataSize);
    return k + 10;
}

}  // namespace

bool validName(const char* n) {
    size_t len = strlen(n);
    if (len < 1 || len > kMaxName || n[0] == '-' || n[len - 1] == '-') return false;
    for (size_t i = 0; i < len; ++i)
        if (!(islower((unsigned char)n[i]) || isdigit((unsigned char)n[i]) || n[i] == '-')) return false;
    return true;
}

bool readName(const uint8_t* msg, size_t size, size_t* pos, char* out, size_t cap) {
    size_t p = *pos, n = 0;
    bool jumped = false;
    for (int hops = 0; hops < 16; ++hops) {
        if (p >= size) return false;
        uint8_t len = msg[p];
        if ((len & 0xC0) == 0xC0) {
            if (p + 1 >= size) return false;
            if (!jumped) *pos = p + 2;
            jumped = true;
            p = (size_t)(len & 0x3F) << 8 | msg[p + 1];
            continue;
        }
        if (len == 0) {
            if (!jumped) *pos = p + 1;
            out[n] = 0;
            return true;
        }
        if (len > 63 || p + 1 + len > size || n + len + 2 > cap) return false;
        if (n) out[n++] = '.';
        for (size_t i = 0; i < len; ++i) out[n++] = (char)tolower(msg[p + 1 + i]);
        p += 1 + len;
    }
    return false;
}

Asked asked(const uint8_t* msg, size_t size, const char* name, bool legacy) {
    Asked a;
    if (size < 12 || (msg[2] & 0x80)) return a;   // too short, or a response
    a.id = get16(msg);
    char want[kMaxName + 8], q[96];
    snprintf(want, sizeof want, "%s.local", name);
    uint16_t questions = get16(msg + 4);
    size_t pos = 12;
    for (uint16_t i = 0; i < questions && pos < size; ++i) {
        if (!readName(msg, size, &pos, q, sizeof q) || pos + 4 > size) break;
        uint16_t type = get16(msg + pos), cls = get16(msg + pos + 2);
        pos += 4;
        if ((type == kTypeA || type == kTypeAny || (type == kTypeAaaa && !legacy)) && (cls & 0x7FFF) == kClassIn && !strcmp(q, want)) {
            a.answer = true;
            a.unicast = a.unicast || (cls & kUnicastReply);
        }
    }
    return a;
}

size_t buildAnswer(uint8_t* out, const char* n, uint32_t ip, uint16_t id, bool legacy) {
    memset(out, 0, 12);
    put16(out, legacy ? id : 0);
    put16(out + 2, 0x8400);   // response, authoritative
    put16(out + 4, legacy ? 1 : 0);
    put16(out + 6, 1);
    put16(out + 10, legacy ? 0 : 1);
    size_t k = 12;
    if (legacy) {
        k += encodeName(n, out + k);
        put16(out + k, kTypeA);
        put16(out + k + 2, kClassIn);
        k += 4;
    }
    const uint16_t cls = legacy ? kClassIn : (uint16_t)(kClassIn | kCacheFlush);
    k += putRecord(out + k, n, kTypeA, cls, 4);
    memcpy(out + k, &ip, 4);   // already network order
    k += 4;
    if (legacy) return k;
    // Of the types up to 7, one byte of them, only A.
    k += putRecord(out + k, n, kTypeNsec, cls, strlen(n) + 8 + 3);
    k += encodeName(n, out + k);
    out[k] = 0, out[k + 1] = 1, out[k + 2] = 0x80 >> kTypeA;
    return k + 3;
}

}  // namespace mdns
