#include "voice_flash.h"

#include <stdio.h>
#include <string.h>

#include <new>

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
};

size_t slotIndex(Slot slot) { return static_cast<size_t>(slot); }

void copyType(char dst[24], const char* src) {
    memset(dst, 0, 24);
    if (!src) return;
    size_t n = strlen(src);
    if (n >= 24) n = 23;
    memcpy(dst, src, n);
}

// Tells the caller which HTTP answer and text to give. Always false.
bool refuse(int status, const char* text, int* httpStatus, const char** why) {
    if (httpStatus) *httpStatus = status;
    if (why) *why = text;
    return false;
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
        bool dropped = false;
        for (size_t i = 0; i < kSlotCount; ++i) {
            if (h.entries[i].size > kSlots[i].maxSize || h.entries[i].type[23] != '\0') dropped = true;
            else entries_[i] = h.entries[i];
        }
        for (size_t i = kSlotCount; i < kSlotCount + kGivenUp; ++i) dropped = dropped || h.entries[i].size;
        // A pack from when it had more room: both its parts go, the pilots' clips stay.
        // Written at once, as the laps are about to overwrite its end.
        if (h.entries[slotIndex(Slot::PackMp3)].size > kPackMp3MaxSize) entries_[slotIndex(Slot::PackJson)] = Entry{};
        if (dropped && !commitHeader()) ready_ = false;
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
    buf_.reset();
    failed_ = false;
    dirtyData_ = false;
    written_ = 0;
    flushed_ = 0;
    bufLen_ = 0;
    fnv1a_ = kFnvOffset;
    memset(writeType_, 0, sizeof writeType_);

    if (!ready_) {
        return refuse(503, "storage unavailable", httpStatus, why);
    }
    if (!sp) {
        return refuse(400, "invalid slot", httpStatus, why);
    }
    if (declaredSize > sp->maxSize) {
        return refuse(413, "payload too large", httpStatus, why);
    }

    if (sp->customAudioType) {
        if (!sanitizeAudioType(rawContentType, writeType_)) copyType(writeType_, sp->defaultType);
    } else {
        copyType(writeType_, sp->defaultType);
    }

    buf_.reset(new (std::nothrow) uint8_t[kSector]);
    if (!buf_) return refuse(503, "not enough memory now: try again", httpStatus, why);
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
    if (!backend_->write(sectorOffset, buf_.get(), bufLen_)) return false;
    flushed_ += kSector;
    bufLen_ = 0;
    return true;
}

bool Store::write(const uint8_t* data, size_t n, int* httpStatus, const char** why) {
    if (!writing_ || failed_) {
        return refuse(400, "upload not started", httpStatus, why);
    }
    const SlotSpec* sp = slotSpec(writeSlot_);
    if (!sp) {
        failed_ = true;
        return refuse(500, "invalid slot", httpStatus, why);
    }
    if (n > sp->maxSize || written_ > sp->maxSize - n) {
        failed_ = true;
        return refuse(413, "payload too large", httpStatus, why);
    }
    if (n == 0) return true;
    if (!data) {
        failed_ = true;
        return refuse(400, "invalid buffer", httpStatus, why);
    }

    fnv1a_ = fnv1aUpdate(fnv1a_, data, n);
    size_t pos = 0;
    while (pos < n) {
        size_t take = kSector - bufLen_;
        if (take > n - pos) take = n - pos;
        memcpy(buf_.get() + bufLen_, data + pos, take);
        bufLen_ += take;
        pos += take;
        if (bufLen_ == kSector && !flushSector()) {
            failed_ = true;
            return refuse(500, "flash write failed", httpStatus, why);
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

// A write that failed after it began to overwrite the slot: what it held is gone.
void Store::dropOverwritten() {
    if (dirtyData_ && entries_[slotIndex(writeSlot_)].size != 0) {
        memset(&entries_[slotIndex(writeSlot_)], 0, sizeof(Entry));
        commitHeader();
    }
    dirtyData_ = false;
}

bool Store::writeFinish(uint32_t* outBytes, int* httpStatus, const char** why) {
    const bool ok = finish(outBytes, httpStatus, why);
    buf_.reset();
    return ok;
}

bool Store::finish(uint32_t* outBytes, int* httpStatus, const char** why) {
    if (!writing_) {
        return refuse(400, "upload not started", httpStatus, why);
    }
    writing_ = false;
    if (failed_) {
        dropOverwritten();
        return refuse(500, "upload failed", httpStatus, why);
    }
    if (written_ == 0) {
        return refuse(400, "empty upload", httpStatus, why);
    }
    if (bufLen_ > 0 && !flushSector()) {
        dropOverwritten();
        return refuse(500, "flash write failed", httpStatus, why);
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
        return refuse(500, "flash write failed", httpStatus, why);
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
    buf_.reset();
    dropOverwritten();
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
