// The parts of the ready-made libraries left out of the image
// (unused_parts.cpp, unused_lwip.cpp), when one is called after all.
#pragma once

#include <stddef.h>

namespace unusedParts {

// The name of the i:th different function that has refused since the start,
// or null. The first four are kept.
const char* called(size_t i);

// For a stand-in that should never be called. Any task or an interrupt: only
// keeps the name (a literal).
void refuse(const char* name) noexcept;   // noexcept: 1.5 kB less in the image

}  // namespace unusedParts
