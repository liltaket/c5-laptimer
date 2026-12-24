#include "kept.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace kept {
namespace {

constexpr uint8_t kMagic[4] = {'C', '5', 'K', 'P'};
constexpr uint32_t kVersion = 1, kHash = 2166136261u;

uint32_t hashOf(uint32_t h, const void* p, size_t n) {   // FNV-1a
    for (const uint8_t* b = static_cast<const uint8_t*>(p); n--; ++b) h = (h ^ *b) * 16777619u;
    return h;
}

struct Lens {
    uint32_t rev;
    uint16_t value;
    uint8_t key, zero;
};
static_assert(sizeof(Lens) == kItemHead);

struct Item {
    uint32_t rev;
    const char *key, *value;
    size_t keyLen, valueLen;
};

// Whether an item with these can be at `at` of the used bytes.
bool fits(const Lens& l, size_t used, size_t at) {
    return l.key && l.key <= kKeyLen && l.value && l.value <= kValueLen && used - at - sizeof l >= (size_t)l.key + l.value;
}

// The item at `at` of the used bytes; false at the end, or where none can be.
bool readItem(const uint8_t* items, size_t used, size_t at, Item* out, size_t* next) {
    Lens l;
    if (at > used || used - at < sizeof l) return false;
    memcpy(&l, items + at, sizeof l);
    if (!fits(l, used, at)) return false;
    const char* p = reinterpret_cast<const char*>(items + at + sizeof l);
    *out = {l.rev, p, p + l.key, l.key, l.value};
    *next = at + sizeof l + l.key + l.value;
    return true;
}

bool keyGood(const char* p, size_t n) {
    if (!n || n > kKeyLen) return false;
    for (; n--; ++p)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.' || *p == '/')) return false;
    return true;
}

bool valueGood(const char* p, size_t n) {
    if (n > kValueLen) return false;
    for (; n--; ++p)
        if ((uint8_t)*p < 0x20 || *p == 0x7F) return false;
    return true;
}

// Where the key is; false without it.
bool find(const uint8_t* items, size_t used, const char* key, size_t keyLen, Item* out, size_t* at, size_t* next) {
    for (*at = 0; readItem(items, used, *at, out, next); *at = *next)
        if (out->keyLen == keyLen && !memcmp(out->key, key, keyLen)) return true;
    return false;
}

// Puts the item last in the list, or takes it away without a value. There is room. False: it is as it was.
bool put(uint8_t* items, size_t* used, uint32_t rev, const char* key, size_t keyLen, const char* value, size_t valueLen) {
    Item x;
    size_t at, next;
    const bool have = find(items, *used, key, keyLen, &x, &at, &next);
    if (have ? x.valueLen == valueLen && !memcmp(x.value, value, valueLen) : !valueLen) return false;
    if (have) {
        memmove(items + at, items + next, *used - next);
        *used -= next - at;
    }
    if (!valueLen) return true;
    const Lens l = {rev, (uint16_t)valueLen, (uint8_t)keyLen, 0};
    memcpy(items + *used, &l, sizeof l);
    memcpy(items + *used + sizeof l, key, keyLen);
    memcpy(items + *used + sizeof l + keyLen, value, valueLen);
    *used += sizeof l + keyLen + valueLen;
    return true;
}

unsigned countOf(const uint8_t* items, size_t used) {
    unsigned n = 0;
    Item x;
    for (size_t at = 0; readItem(items, used, at, &x, &at);) ++n;
    return n;
}

bool own(const char* key, size_t n) {
    for (const char* k : kOwn)
        if (strlen(k) == n && !memcmp(k, key, n)) return true;
    return false;
}

}  // namespace

Kept::~Kept() { free(items_); }

bool Kept::begin(laps::Flash* flash, uint32_t random, uint32_t random2) {
    flash_ = nullptr;
    free(items_);
    items_ = nullptr;
    used_ = 0;
    rev_ = from_ = 0;
    unsaved_ = failed_ = false;
    copy_ = 1;
    erased_ = 0;
    run_ = random;
    store_ = random2;
    if (!flash || flash->size() < 2 * kCopySize) return false;
    flash_ = flash;
    Head h[2];
    const Found found[2] = {check(0, &h[0]), check(1, &h[1])};
    const bool good[2] = {found[0] == Found::Good, found[1] == Found::Good};
    if (found[0] == Found::Leave || found[1] == Found::Leave) return flash_ = nullptr, false;
    if (good[0] || good[1]) {
        copy_ = !good[0] || (good[1] && h[1].rev > h[0].rev);
        store_ = h[copy_].store;
        rev_ = from_ = h[copy_].rev;
        used_ = h[copy_].size;
    }
    countBlank();
    return true;
}

Kept::Found Kept::check(unsigned copy, Head* h) const {
    const uint32_t at = copy * kCopySize;
    if (!flash_->read(at, h, sizeof *h)) return Found::Leave;
    if (memcmp(h->magic, kMagic, sizeof kMagic) || hashOf(kHash, h, offsetof(Head, whole)) != h->whole) return Found::None;
    if (h->version > kVersion) return Found::Leave;
    if (h->version != kVersion || h->size > kMax) return Found::None;
    uint32_t hash = hashOf(kHash, h, offsetof(Head, hash));
    uint8_t b[256];
    for (size_t i = 0; i < h->size; i += sizeof b) {
        const size_t n = h->size - i < sizeof b ? h->size - i : sizeof b;
        if (!flash_->read(at + sizeof *h + i, b, n)) return Found::Leave;
        hash = hashOf(hash, b, n);
    }
    if (hash != h->hash) return Found::None;
    Lens l;
    for (size_t p = 0; p < h->size; p += sizeof l + l.key + l.value) {
        if (h->size - p < sizeof l) return Found::None;
        if (!flash_->read(at + sizeof *h + p, &l, sizeof l)) return Found::Leave;
        if (!fits(l, h->size, p)) return Found::None;
    }
    return Found::Good;
}

// n of the used bytes.
bool Kept::load(size_t at, void* to, size_t n) const {
    if (items_) return memcpy(to, items_ + at, n), true;
    for (size_t i = 0; i < n; i += kPiece)
        if (!flash_->read(copy_ * kCopySize + sizeof(Head) + at + i, static_cast<uint8_t*>(to) + i, n - i < kPiece ? n - i : kPiece)) return false;
    return true;
}

// The used bytes, all of them as they were saved, or false.
bool Kept::read(uint8_t* to) const {
    if (!used_) return true;
    if (!load(0, to, used_)) return false;
    Head h;
    return items_ || (flash_->read(copy_ * kCopySize, &h, sizeof h) && h.size == used_ &&
                      hashOf(hashOf(kHash, &h, offsetof(Head, hash)), to, used_) == h.hash);
}

// The used bytes in a block of the heap with room for more, or null and why.
uint8_t* Kept::copyWith(size_t more, const char** why) const {
    uint8_t* items = static_cast<uint8_t*>(malloc(used_ + more + 1));
    *why = "no memory";
    if (!items || read(items)) return items;
    *why = "the list could not be read";
    free(items);
    return nullptr;
}

// The list from now on, until it is saved.
void Kept::keep(uint8_t* items, size_t used, uint32_t nowMs) {
    free(items_);
    uint8_t* less = static_cast<uint8_t*>(realloc(items, used + 1));
    items_ = less ? less : items;
    used_ = used;
    ++rev_;
    if (!unsaved_) sinceMs_ = nowMs;
    unsaved_ = true;
    changedMs_ = nowMs;
}

void Kept::countBlank() {
    for (erased_ = 0; erased_ < kBlocks && blank(erased_);) ++erased_;
}

bool Kept::blank(uint32_t block) {
    uint8_t b[256];
    for (uint32_t i = 0; i < laps::kBlock; i += sizeof b) {
        if (!flash_->read(spareAt() + block * laps::kBlock + i, b, sizeof b)) return false;
        for (uint8_t x : b)
            if (x != 0xFF) return false;
    }
    return true;
}

void Kept::tag(char out[kTagLen]) const { snprintf(out, kTagLen, "%08lx-%lu", (unsigned long)run_, (unsigned long)rev_); }

size_t Kept::head(char out[kHeadLen], const char* was) const {
    char t[kTagLen];
    tag(t);
    return (size_t)snprintf(out, kHeadLen, "{%s\"store\":\"%08lx\",\"tag\":\"%s\",\"rev\":%lu,\"from\":%lu,\"used\":%u,\"max\":%u,\"saved\":%s,\"error\":%s%s%s%s}",
                            was ? "\"ok\":true," : "", (unsigned long)store_, t, (unsigned long)rev_, (unsigned long)from_, (unsigned)used_, (unsigned)kMax,
                            unsaved_ ? "false" : "true", failed_ && unsaved_ ? "\"the dongle could not store it: gone after a restart\"" : "null",
                            was ? ",\"was\":\"" : "", was ? was : "", was ? "\"" : "");
}

size_t Kept::text(char out[kTextLen]) const {
    // Into the end of it, and forward from there: a line never reaches the items after it (kTextLen).
    const uint8_t* items = reinterpret_cast<uint8_t*>(out) + kTextLen - used_;
    if (!flash_ || !read(reinterpret_cast<uint8_t*>(out) + kTextLen - used_)) return 0;
    size_t n = head(out);
    out[n++] = '\n';
    Item x;
    for (size_t at = 0; readItem(items, used_, at, &x, &at);) {
        memmove(out + n, x.key, x.keyLen);
        n += x.keyLen;
        n += (size_t)snprintf(out + n, 13, "\t%lu\t", (unsigned long)x.rev);
        memmove(out + n, x.value, x.valueLen);
        n += x.valueLen;
        out[n++] = '\n';
    }
    out[n] = 0;
    return n;
}

int Kept::change(const char* store, const char* body, size_t n, uint32_t nowMs, char out[kHeadLen], const char* read) {
    auto no = [&](int status, const char* why) {
        snprintf(out, kHeadLen, "{\"ok\":false,\"error\":\"%s\"}", why);
        return status;
    };
    if (!flash_) return no(503, "no storage");
    char name[9];
    snprintf(name, sizeof name, "%08lx", (unsigned long)store_);
    if (strcmp(store, name)) {
        snprintf(out, kHeadLen, "{\"ok\":false,\"error\":\"another list\",\"store\":\"%s\",\"rev\":%lu}", name, (unsigned long)rev_);
        return 409;
    }
    char was[kTagLen];
    tag(was);
    if (*read && strcmp(read, was)) {
        snprintf(out, kHeadLen, "{\"ok\":false,\"error\":\"changed since it was read\",\"tag\":\"%s\"}", was);
        return 409;
    }
    if (n > kMaxBody) return no(413, "too much at once");
    // On a copy, so that all of it is taken or none.
    size_t lines = 1;
    for (size_t i = 0; i < n; ++i) lines += body[i] == '\n';
    const char* why;
    struct Block {
        uint8_t* p;
        ~Block() { free(p); }
    } copy = {copyWith(n + lines * kItemHead, &why)};
    if (!copy.p) return no(503, why);
    uint8_t* const work = copy.p;
    size_t used = used_;
    bool changed = false;
    for (const char *p = body, *end = body + n; p < end;) {
        const char* stop = static_cast<const char*>(memchr(p, '\n', end - p));
        if (!stop) stop = end;
        const char *line = p, *tab = static_cast<const char*>(memchr(p, '\t', stop - p));
        p = stop + 1;
        if (line == stop) continue;
        if (!tab || !keyGood(line, tab - line)) return no(400, "a line is key, tab, value");
        const size_t keyLen = tab - line, valueLen = stop - tab - 1;
        if (!valueGood(tab + 1, valueLen)) return no(400, "a value is at most 2000 bytes without control characters");
        if (own(line, keyLen)) return no(400, "that key is the dongle's to write");
        if (put(work, &used, rev_ + 1, line, keyLen, tab + 1, valueLen)) changed = true;
    }
    const unsigned count = countOf(work, used);
    if (used > kMax || count > kItems) {
        snprintf(out, kHeadLen, "{\"ok\":false,\"error\":\"no room\",\"over\":%u}", (unsigned)(used > kMax ? used - kMax : 0));
        return 413;
    }
    if (changed) {
        copy.p = nullptr;
        keep(work, used, nowMs);
    }
    head(out, was);
    return 200;
}

int Kept::get(const char* key, char out[kValueLen + 1], const char** why) const {
    *why = nullptr;
    if (!flash_ || !used_) return -1;
    *why = "the list could not be read";
    Head h;
    if (!items_ && check(copy_, &h) != Found::Good) return -1;
    Lens l;
    char k[kKeyLen];
    for (size_t p = 0; p < used_; p += sizeof l + l.key + l.value) {
        if (!load(p, &l, sizeof l) || !fits(l, used_, p) || !load(p + sizeof l, k, l.key)) return -1;
        if (strlen(key) != l.key || memcmp(k, key, l.key)) continue;
        if (!load(p + sizeof l + l.key, out, l.value)) return -1;
        *why = nullptr;
        out[l.value] = 0;
        return l.value;
    }
    *why = nullptr;
    return -1;
}

const char* Kept::set(const char* key, const char* value, uint32_t nowMs) {
    if (!flash_) return "no storage";
    if (!value) value = "";
    const size_t keyLen = strlen(key), valueLen = strlen(value);
    if (!keyGood(key, keyLen) || !valueGood(value, valueLen)) return "not an item";
    const char* why;
    uint8_t* items = copyWith(kItemHead + keyLen + valueLen, &why);
    if (!items) return why;
    size_t used = used_;
    const bool changed = put(items, &used, rev_ + 1, key, keyLen, value, valueLen);
    const bool room = !changed || !valueLen || (used <= kMax && countOf(items, used) <= kItems);
    if (changed && room) keep(items, used, nowMs);
    else free(items);
    return room ? nullptr : "no room";
}

void Kept::tick(uint32_t nowMs, bool mayStop) {
    if (!flash_ || !mayStop || (failed_ && nowMs - failedMs_ < kFailedMs)) return;
    if (erased_ < kBlocks) {
        // Its head's block first: half an old copy is none.
        if (flash_->erase(spareAt() + erased_ * laps::kBlock) && blank(erased_)) countBlank();
        else failed_ = true, failedMs_ = nowMs;
        return;
    }
    if (!unsaved_ || (nowMs - changedMs_ < kCalmMs && nowMs - sinceMs_ < kLongestMs)) return;
    failed_ = !save();
    if (failed_) failedMs_ = nowMs;
}

void Kept::beforeRestart() {
    if (!flash_ || !unsaved_) return;
    for (; erased_ < kBlocks; ++erased_)
        if (!flash_->erase(spareAt() + erased_ * laps::kBlock) || !blank(erased_)) return;
    save();
}

bool Kept::save() {
    Head h = {{}, kVersion, store_, rev_, (uint32_t)used_, 0, 0};
    memcpy(h.magic, kMagic, sizeof kMagic);
    h.hash = hashOf(hashOf(kHash, &h, offsetof(Head, hash)), items_, used_);
    h.whole = hashOf(kHash, &h, offsetof(Head, whole));
    const uint32_t at = spareAt();
    erased_ = 0;   // whatever becomes of it
    if (used_ && !flash_->write(at + sizeof h, items_, used_)) return false;
    uint8_t b[256];
    for (size_t i = 0; i < used_; i += sizeof b) {
        const size_t n = used_ - i < sizeof b ? used_ - i : sizeof b;
        if (!flash_->read(at + sizeof h + i, b, n) || memcmp(b, items_ + i, n)) return false;
    }
    Head back;
    if (!flash_->write(at, &h, sizeof h) || !flash_->read(at, &back, sizeof back) || memcmp(&back, &h, sizeof h)) return false;
    copy_ ^= 1;
    unsaved_ = false;
    free(items_);
    items_ = nullptr;
    countBlank();
    return true;
}

}  // namespace kept
