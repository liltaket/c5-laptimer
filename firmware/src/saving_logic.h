// The power saving settings' limits (hw::SavingSettings), without ESP-IDF
// for the PC tests (test/test_rest.cpp).
#pragma once

#include "hw_json.h"

namespace saving {
constexpr int kMinRestMin = 1, kMaxRestMin = 240;
// Above 8 looks a second the noise reference creeps up faster than a drone
// flying in raises the level (rest_logic.h, kNoiseCreep).
constexpr int kMinLooks = 1, kMaxLooks = 8;
constexpr char kRange[] = "rest_min must be 1-240, looks_per_s 1-8";
inline bool valid(const hw::SavingSettings& s) {
    return s.restMin >= kMinRestMin && s.restMin <= kMaxRestMin && s.looksPerS >= kMinLooks &&
           s.looksPerS <= kMaxLooks;
}
}  // namespace saving
