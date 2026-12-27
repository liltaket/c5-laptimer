// What the stand-ins have refused (unused_parts.h). Apart from them, as it also
// runs on a PC (test/lwip).
#include "unused_parts.h"

#include <atomic>
#include <iterator>

namespace {
std::atomic<const char*> refused[4];   // different names, in order
}

void unusedParts::refuse(const char* name) noexcept {
    for (auto& slot : refused) {
        const char* there = nullptr;
        if (slot.compare_exchange_strong(there, name) || there == name) return;
    }
}

const char* unusedParts::called(size_t i) { return i < std::size(refused) ? refused[i].load() : nullptr; }
