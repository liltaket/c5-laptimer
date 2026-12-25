// The scan steps aside for the tasks below it (c5lt.h, task priorities).
// test/test_lend.cpp.
#pragma once

namespace lend {
// Of the scan's own task, once, at kScanPriority.
void begin();
// Between two scan cycles: the tasks below the scan that are ready run now,
// for kLendUs at most. With none ready this returns at once.
void now();
}  // namespace lend
