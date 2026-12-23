// The parts of the ready-made libraries left out of the image
// (unused_parts.cpp), when one is called after all.
#pragma once

#include <stddef.h>

namespace unusedParts {

// The name of the i:th different function that has refused since the start,
// or null. The first four are kept.
const char* called(size_t i);

}  // namespace unusedParts
