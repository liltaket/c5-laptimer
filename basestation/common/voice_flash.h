// Raw flash storage for the offline voice pack and per-pilot audio clips in
// the tail 384 KiB (0x100000..0x160000) of the S3's spiffs data partition,
// leaving 0x000000..0x100000 (1 MiB) untouched for ota_store.
//
// No filesystem library is used: a single 4 KiB header sector at 0x13F000
// holds fixed-slot metadata (size, FNV-1a hash, MIME type) and is erased and
// rewritten atomically only on writeFinish() or remove(). Streaming uploads
// buffer at most one 4 KiB sector in RAM.
//
// No ESP-IDF or Arduino headers here: tested on a PC in test/test_voice_store.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <memory>

namespace voiceFlash {

constexpr uint32_t kSector = 0x1000;          // 4 KiB flash erase sector
constexpr uint32_t kRegionStart = 0x100000;   // first byte after ota_store (tools/ota_package.py reads it)
constexpr uint32_t kRegionEnd = 0x160000;     // end of 1,408 KiB spiffs partition
constexpr uint32_t kPackMp3Offset = kRegionStart;
constexpr uint32_t kPackMp3MaxSize = 0x34000;    // 208 KiB = 212,992 B
// The copy of the timers' saved laps (lap_copy.h), of the end of what was the
// pack's: a pack from before that is dropped, and the page installs it again.
constexpr uint32_t kLapsOffset = 0x134000;
constexpr uint32_t kLapsSize = 0x8000;           // 32 KiB
constexpr uint32_t kPackJsonOffset = 0x13C000;
constexpr uint32_t kPackJsonMaxSize = 0x3000;    // 12 KiB = 12,288 B
constexpr uint32_t kHeaderOffset = 0x13F000;
constexpr uint32_t kPilotsOffset = 0x140000;
constexpr uint32_t kPilotMaxSize = 0x4000;       // 16 KiB = 16,384 B each
constexpr int kPilotCount = 6;
// What the station keeps for its pilots (kept.h), in what were the places of
// the last two channels' clips: one from before that is dropped.
constexpr uint32_t kKeptOffset = 0x158000;
constexpr uint32_t kKeptSize = 0x8000;           // 32 KiB
// Where 0.1.0-alpha.9 kept the header (now package space). The pilot clips have
// not moved, so begin() takes their entries from it.
constexpr uint32_t kAlpha9HeaderOffset = 0x0E0000;

static_assert((kPackMp3MaxSize | kLapsSize | kPackJsonMaxSize | kPilotMaxSize) % kSector == 0, "whole sectors");
static_assert(kPackMp3Offset + kPackMp3MaxSize == kLapsOffset, "the laps start right after pack.mp3");
static_assert(kLapsOffset + kLapsSize == kPackJsonOffset, "pack.json starts right after the laps");
static_assert(kPackJsonOffset + kPackJsonMaxSize == kHeaderOffset, "the header starts right after pack.json");
static_assert(kHeaderOffset + kSector == kPilotsOffset, "pilots start right after the header");
static_assert(kPilotsOffset + kPilotCount * kPilotMaxSize == kKeptOffset, "the pilots' list starts right after their clips");
static_assert(kKeptOffset + kKeptSize == kRegionEnd, "it ends exactly at 0x160000");

enum class Slot : uint8_t {
    PackMp3 = 0,
    PackJson = 1,
    Pilot0 = 2,
    Pilot1 = 3,
    Pilot2 = 4,
    Pilot3 = 5,
    Pilot4 = 6,
    Pilot5 = 7,
    Count = 8,
};

constexpr size_t kSlotCount = static_cast<size_t>(Slot::Count);
constexpr uint8_t kMagic[4] = {'C', '5', 'V', 'P'};
constexpr uint32_t kVersion = 1;
constexpr size_t kGivenUp = 2;                // entries in the header for places there are no more

struct SlotSpec {
    uint32_t offset;
    uint32_t maxSize;
    const char* defaultType;
    bool customAudioType;
};

struct Entry {
    uint32_t size;
    uint32_t fnv1a;
    char type[24];
};
static_assert(sizeof(Entry) == 32, "Entry is 32 bytes without padding");

struct Header {
    uint8_t magic[4];
    uint32_t version;
    Entry entries[kSlotCount + kGivenUp];
    uint32_t headerFnv1a;
};
static_assert(sizeof(Header) <= kSector, "Header fits in one 4 KiB sector");

const SlotSpec* slotSpec(Slot slot);
bool pilotSlot(int seat, Slot* out);

// Sanitize a Content-Type header into a plain "audio/<subtype>" token that
// fits in Entry::type (<= 23 chars + NUL). Returns false if invalid.
bool sanitizeAudioType(const char* raw, char out[24]);

// Format a quoted ETag ("<size>-<8hex>") from a non-empty entry.
void formatEtag(const Entry& e, char out[24]);

class Backend {
public:
    virtual ~Backend() = default;
    virtual uint32_t partitionSize() const = 0;
    virtual bool read(uint32_t offset, uint8_t* out, size_t n) = 0;
    virtual bool eraseSector(uint32_t offset) = 0;
    virtual bool write(uint32_t offset, const uint8_t* data, size_t n) = 0;
};

class Store {
public:
    bool begin(Backend* backend);
    bool ready() const { return ready_; }

    Entry entry(Slot slot) const;
    uint32_t maxSlotSize(Slot slot) const;
    const char* contentType(Slot slot) const;

    bool read(Slot slot, uint32_t at, uint8_t* out, size_t n) const;

    // Streaming upload into a slot. declaredSize == 0 means unknown/omitted.
    // It takes a sector of memory until writeFinish() or writeAbort(): 503 without.
    bool writeBegin(Slot slot, const char* rawContentType, uint32_t declaredSize, int* httpStatus, const char** why);
    bool write(const uint8_t* data, size_t n, int* httpStatus, const char** why);
    bool writeFinish(uint32_t* outBytes, int* httpStatus, const char** why);
    void writeAbort();

    // Clear a slot's entry in the header sector.
    bool remove(Slot slot, const char** why);

private:
    bool readHeader(uint32_t offset, Header& h);
    bool flushSector();
    bool finish(uint32_t* outBytes, int* httpStatus, const char** why);
    bool commitHeader();
    void dropOverwritten();

    Backend* backend_ = nullptr;
    bool ready_ = false;
    Entry entries_[kSlotCount] = {};

    // Active streaming upload state.
    bool writing_ = false;
    bool failed_ = false;
    bool dirtyData_ = false;
    Slot writeSlot_ = Slot::PackMp3;
    uint32_t written_ = 0;
    uint32_t flushed_ = 0;
    uint32_t fnv1a_ = 0;
    size_t bufLen_ = 0;
    char writeType_[24] = {};
    std::unique_ptr<uint8_t[]> buf_;   // a sector, only during an upload
};

}  // namespace voiceFlash
