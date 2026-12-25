// Text and JSON written piece by piece into a fixed buffer, never cut short:
// a piece that does not fit is left out, and so is all that comes after it.
#pragma once

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

struct TextOut {
    char* out;
    size_t cap, n = 0;
    bool full = false;

    void add(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        va_list args;
        va_start(args, fmt);
        const int m = vsnprintf(at(), room(), fmt, args);
        va_end(args);
        if (m < 0 || (size_t)m >= room()) full = true;
        else n += (size_t)m;
    }
    // For who writes a piece itself: into at(), at most room() bytes, and then
    // says how many here, 0 if it did not fit.
    char* at() { return out + n; }
    size_t room() const { return full ? 0 : cap - n; }
    void wrote(size_t m) {
        if (!m) full = true;
        n += m;
    }
    // Of the whole text, 0 if something did not fit.
    size_t length() const { return full ? 0 : n; }
};

// How much text snprintf left in a buffer of cap bytes when it returned m.
inline size_t textLength(int m, size_t cap) { return m < 0 || !cap ? 0 : (size_t)m < cap ? (size_t)m : cap - 1; }
