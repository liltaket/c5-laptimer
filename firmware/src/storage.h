// The settings storage (NVS): every module keeps its settings there.
#pragma once

namespace storage {
// Once at boot, after the log and before the first module reads its settings.
// Storage that cannot be read any more (full of old pages, or written by a
// newer ESP-IDF) is erased. That, and a failure, go into the log: the
// settings are then the defaults.
void begin();
}  // namespace storage
