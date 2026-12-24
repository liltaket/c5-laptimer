// Fields of a form-encoded body or query ("a=1&b=2"), as the page sends them
// (no escapes): shared by race_json.cpp and the base station's API
// (basestation/common/base_link.cpp). No ESP-IDF here.
#pragma once

#include <stddef.h>

namespace form {

// Whether key is there, however long its value, or whatever it is.
bool has(const char* form, const char* key);
// The value of key, false if absent or longer than cap - 1.
bool text(const char* form, const char* key, char* out, size_t cap);
// False if absent or not a whole number.
bool integer(const char* form, const char* key, long* out);

}  // namespace form
