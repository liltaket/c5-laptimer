#include "voice_flash.h"

#include <stdio.h>
#include <string.h>

namespace voiceFlash {
namespace {

constexpr uint32_t kFnvOffset = 2166136261u;
constexpr uint32_t kFnvPrime = 16777619u;

uint32_t fnv1aUpdate(uint32_t h, const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= kFnvPrime;
    }
    return h;
}

uint32_t headerHash(const Header& h) {
    return fnv1aUpdate(kFnvOffset, reinterpret_cast<const uint8_t*>(&h), offsetof(Header, headerFnv1a));
}

constexpr SlotSpec kSlots[kSlotCount] = {
    {kPackMp3Offset, kPackMp3MaxSize, "audio/mpeg", false},
    {kPackJsonOffset, kPackJsonMaxSize, "application/json", false},
    {kPilotsOffset + 0 * kPilotMaxSize, kPilotMaxSize, "audio/mpeg", true},
    {kPilotsOffset + 1 * kPilotMaxSize, kPilotMaxSize, "audio/mpeg", true},
    {kPilotsOffset + 2 * kPilotMaxSize, kPilotMaxSize, "audio/mpeg", true},
    {kPilotsOffset + 3 * kPilotMaxSize, kPilotMaxSize, "audio/mpeg", true},
    {kPilotsOffset + 4 * kPilotMaxSize, kPilotMaxSize, "audio/mpeg", true},
    {kPilotsOffset + 5 * kPilotMaxSize, kPilotMaxSize, "audio/mpeg", true},
    {kPilotsOffset + 6 * kPilotMaxSize, kPilotMaxSize, "audio/mpeg", true},
    {kPilotsOffset + 7 * kPilotMaxSize, kPilotMaxSize, "audio/mpeg", true},
};

size_t slotIndex(Slot slot) { return static_cast<size_t>(slot); }

void copyType(char dst[24], const char* src) {
    memset(dst, 0, 24);
    if (!src) return;
    size_t n = strlen(src);
    if (n >= 24) n = 23;
    memcpy(dst, src, n);
}

}  // namespace

const SlotSpec* slotSpec(Slot slot) {
    size_t idx = slotIndex(slot);
    return idx < kSlotCount ? &kSlots[idx] : nullptr;
}

bool pilotSlot(int seat, Slot* out) {
    if (seat < 0 || seat >= kPilotCount || !out) return false;
    *out = static_cast<Slot>(static_cast<uint8_t>(Slot::Pilot0) + seat);
    return true;
}

bool sanitizeAudioType(const char* raw, char out[24]) {
    memset(out, 0, 24);
    if (!raw || !*raw) return false;
    size_t n = 0;
    const char* p = raw;
    for (; *p; ++p) {
        char c = *p;
        if (c == ';' || c == ' ' || c == '\t') break;
        if (n >= 23) {
            out[0] = 0;
            return false;
        }
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '.' || c == '+';
        if (!ok) {
            out[0] = 0;
            return false;
        }
        out[n++] = c;
    }
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '\0' && *p != ';') {
        out[0] = 0;
        return false;
    }
    out[n] = 0;
    if (n <= 6 || strncmp(out, "audio/", 6) != 0) {
        out[0] = 0;
        return false;
    }
    return true;
}

void formatEtag(const Entry& e, char out[24]) {
    snprintf(out, 24, "\"%lu-%08lx\"", static_cast<unsigned long>(e.size), static_cast<unsigned long>(e.fnv1a));
}

bool Store::begin(Backend* backend) {
    backend_ = nullptr;
    ready_ = false;
    writing_ = false;
    failed_ = false;
    dirtyData_ = false;
    memset(entries_, 0, sizeof entries_);

    if (!backend) return false;
    const uint32_t partSize = backend->partitionSize();
    if (partSize < kRegionEnd || kHeaderOffset + kSector > partSize) return false;
    for (size_t i = 0; i < kSlotCount; ++i) {
        const SlotSpec& sp = kSlots[i];
        if (sp.offset < kRegionStart || sp.maxSize == 0 || (sp.offset % kSector) != 0 ||
            (sp.maxSize % kSector) != 0 || sp.offset > partSize || sp.maxSize > partSize - sp.offset) {
            return false;
        }
    }

    backend_ = backend;
    ready_ = true;

    Header h;
    if (readHeader(kHeaderOffset, h)) {
        bool valid = true;
        for (size_t i = 0; i < kSlotCount; ++i) {
            if (h.entries[i].size > kSlots[i].maxSize || h.entries[i].type[23] != '\0') {
                valid = false;
                break;
            }
        }
        if (valid) memcpy(entries_, h.entries, sizeof entries_);
    } else if (readHeader(kAlpha9HeaderOffset, h)) {
        // Only the pilot clips: the pack moved, and the page installs it again.
        bool kept = false;
        for (size_t i = slotIndex(Slot::Pilot0); i < kSlotCount; ++i) {
            const Entry& e = h.entries[i];
            if (e.size == 0 || e.size > kSlots[i].maxSize || e.type[23] != '\0') continue;
            entries_[i] = e;
            kept = true;
        }
        // Written at once: the next update package overwrites the old header.
        if (kept && !commitHeader()) ready_ = false;
    }
    return ready_;
}

bool Store::readHeader(uint32_t offset, Header& h) {
    return backend_->read(offset, reinterpret_cast<uint8_t*>(&h), sizeof h) && memcmp(h.magic, kMagic, 4) == 0 &&
           h.version == kVersion && h.headerFnv1a == headerHash(h);
}

Entry Store::entry(Slot slot) const {
    const SlotSpec* sp = slotSpec(slot);
    if (!ready_ || !sp) return Entry{};
    return entries_[slotIndex(slot)];
}

uint32_t Store::maxSlotSize(Slot slot) const {
    const SlotSpec* sp = slotSpec(slot);
    return sp ? sp->maxSize : 0;
}

const char* Store::contentType(Slot slot) const {
    const SlotSpec* sp = slotSpec(slot);
    if (!sp) return "application/octet-stream";
    if (!sp->customAudioType) return sp->defaultType;
    const Entry& e = entries_[slotIndex(slot)];
    if (e.size > 0 && e.type[0] != '\0') {
        char check[24];
        if (sanitizeAudioType(e.type, check)) return e.type;
    }
    return sp->defaultType;
}

bool Store::read(Slot slot, uint32_t at, uint8_t* out, size_t n) const {
    const SlotSpec* sp = slotSpec(slot);
    if (!ready_ || !sp || !out) return false;
    const Entry& e = entries_[slotIndex(slot)];
    if (e.size == 0 || e.size > sp->maxSize) return false;
    if (at > e.size || n > e.size - at) return false;
    if (n == 0) return true;
    return backend_->read(sp->offset + at, out, n);
}

bool Store::writeBegin(Slot slot, const char* rawContentType, uint32_t declaredSize, int* httpStatus,
                       const char** why) {
    const SlotSpec* sp = slotSpec(slot);
    writing_ = false;
    failed_ = false;
    dirtyData_ = false;
    written_ = 0;
    flushed_ = 0;
    bufLen_ = 0;
    fnv1a_ = kFnvOffset;
    memset(writeType_, 0, sizeof writeType_);

    if (!ready_) {
        if (httpStatus) *httpStatus = 503;
        if (why) *why = "storage unavailable";
        return false;
    }
    if (!sp) {
        if (httpStatus) *httpStatus = 400;
        if (why) *why = "invalid slot";
        return false;
    }
    if (declaredSize > sp->maxSize) {
        if (httpStatus) *httpStatus = 413;
        if (why) *why = "payload too large";
        return false;
    }

    if (sp->customAudioType) {
        if (!sanitizeAudioType(rawContentType, writeType_)) copyType(writeType_, sp->defaultType);
    } else {
        copyType(writeType_, sp->defaultType);
    }

    writeSlot_ = slot;
    writing_ = true;
    return true;
}

bool Store::flushSector() {
    if (bufLen_ == 0) return true;
    const SlotSpec* sp = slotSpec(writeSlot_);
    if (!sp || flushed_ >= sp->maxSize || flushed_ + kSector > sp->maxSize) return false;
    const uint32_t sectorOffset = sp->offset + flushed_;
    if (sectorOffset < kRegionStart || sectorOffset + kSector > backend_->partitionSize()) return false;
    dirtyData_ = true;
    if (!backend_->eraseSector(sectorOffset)) return false;
    if (!backend_->write(sectorOffset, buf_, bufLen_)) return false;
    flushed_ += kSector;
    bufLen_ = 0;
    return true;
}

bool Store::write(const uint8_t* data, size_t n, int* httpStatus, const char** why) {
    if (!writing_ || failed_) {
        if (httpStatus) *httpStatus = 400;
        if (why) *why = "upload not started";
        return false;
    }
    const SlotSpec* sp = slotSpec(writeSlot_);
    if (!sp) {
        failed_ = true;
        if (httpStatus) *httpStatus = 500;
        if (why) *why = "invalid slot";
        return false;
    }
    if (n > sp->maxSize || written_ > sp->maxSize - n) {
        failed_ = true;
        if (httpStatus) *httpStatus = 413;
        if (why) *why = "payload too large";
        return false;
    }
    if (n == 0) return true;
    if (!data) {
        failed_ = true;
        if (httpStatus) *httpStatus = 400;
        if (why) *why = "invalid buffer";
        return false;
    }

    fnv1a_ = fnv1aUpdate(fnv1a_, data, n);
    size_t pos = 0;
    while (pos < n) {
        size_t take = kSector - bufLen_;
        if (take > n - pos) take = n - pos;
        memcpy(buf_ + bufLen_, data + pos, take);
        bufLen_ += take;
        pos += take;
        if (bufLen_ == kSector && !flushSector()) {
            failed_ = true;
            if (httpStatus) *httpStatus = 500;
            if (why) *why = "flash write failed";
            return false;
        }
    }
    written_ += static_cast<uint32_t>(n);
    return true;
}

bool Store::commitHeader() {
    Header h;
    memset(&h, 0, sizeof h);
    memcpy(h.magic, kMagic, 4);
    h.version = kVersion;
    memcpy(h.entries, entries_, sizeof entries_);
    h.headerFnv1a = headerHash(h);
    if (!backend_->eraseSector(kHeaderOffset)) return false;
    return backend_->write(kHeaderOffset, reinterpret_cast<const uint8_t*>(&h), sizeof h);
}

bool Store::writeFinish(uint32_t* outBytes, int* httpStatus, const char** why) {
    if (!writing_) {
        if (httpStatus) *httpStatus = 400;
        if (why) *why = "upload not started";
        return false;
    }
    writing_ = false;
    if (failed_) {
        if (dirtyData_ && entries_[slotIndex(writeSlot_)].size != 0) {
            memset(&entries_[slotIndex(writeSlot_)], 0, sizeof(Entry));
            commitHeader();
        }
        dirtyData_ = false;
        if (httpStatus) *httpStatus = 500;
        if (why) *why = "upload failed";
        return false;
    }
    if (written_ == 0) {
        if (httpStatus) *httpStatus = 400;
        if (why) *why = "empty upload";
        return false;
    }
    if (bufLen_ > 0 && !flushSector()) {
        if (dirtyData_ && entries_[slotIndex(writeSlot_)].size != 0) {
            memset(&entries_[slotIndex(writeSlot_)], 0, sizeof(Entry));
            commitHeader();
        }
        dirtyData_ = false;
        if (httpStatus) *httpStatus = 500;
        if (why) *why = "flash write failed";
        return false;
    }

    Entry prev = entries_[slotIndex(writeSlot_)];
    Entry next = {};
    next.size = written_;
    next.fnv1a = fnv1a_;
    copyType(next.type, writeType_);
    entries_[slotIndex(writeSlot_)] = next;
    if (!commitHeader()) {
        entries_[slotIndex(writeSlot_)] = prev;
        dirtyData_ = false;
        if (httpStatus) *httpStatus = 500;
        if (why) *why = "flash write failed";
        return false;
    }
    dirtyData_ = false;
    if (outBytes) *outBytes = written_;
    return true;
}

void Store::writeAbort() {
    if (!writing_) return;
    writing_ = false;
    failed_ = false;
    bufLen_ = 0;
    if (dirtyData_ && entries_[slotIndex(writeSlot_)].size != 0) {
        memset(&entries_[slotIndex(writeSlot_)], 0, sizeof(Entry));
        commitHeader();
    }
    dirtyData_ = false;
}

bool Store::remove(Slot slot, const char** why) {
    const SlotSpec* sp = slotSpec(slot);
    if (!ready_) {
        if (why) *why = "storage unavailable";
        return false;
    }
    if (!sp) {
        if (why) *why = "invalid slot";
        return false;
    }
    size_t idx = slotIndex(slot);
    if (entries_[idx].size == 0) return true;
    Entry prev = entries_[idx];
    memset(&entries_[idx], 0, sizeof(Entry));
    if (!commitHeader()) {
        entries_[idx] = prev;
        if (why) *why = "flash write failed";
        return false;
    }
    return true;
}

}  // namespace voiceFlash
