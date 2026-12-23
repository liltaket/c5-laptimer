// The update package for the timer (common/ota_update.h), kept in the
// base station's flash so it survives a restart: the first 1 MiB of the
// default partition table's spiffs data partition (1,408 KiB total; the
// last 384 KiB is reserved for voice_store). A small header in its first
// sector says how long the package is; the package follows from the second
// sector (1020 KiB payload). A package is written in order as it is uploaded,
// and the flash erased just ahead of it (common/erase_ahead.h).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "erase_ahead.h"
#include "ota_update.h"

namespace otaStore {

class Store : public base::Store {
public:
    // The partition found; a package kept from before, if there is one.
    bool begin();
    uint32_t size() const override { return size_; }
    bool read(uint32_t at, uint8_t* out, size_t n) override;
    // The largest package that fits.
    uint32_t capacity() const;

    // An upload: begin forgets the package kept, write takes the bytes in
    // order, finish keeps them. False on a flash error or when it is too
    // large; why says which.
    bool writeBegin();
    bool write(const uint8_t* p, size_t n, const char** why);
    bool writeFinish(const char** why);

private:
    const void* partition_ = nullptr;   // esp_partition_t
    uint32_t size_ = 0, written_ = 0;
    EraseAhead ahead_;
    bool writing_ = false, failed_ = false;
};

}  // namespace otaStore
