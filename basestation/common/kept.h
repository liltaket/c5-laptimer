// What the base station keeps for its pilots: who they are, where they sit,
// the heats and the page's settings, so that every page open on it shows the
// same. They are items, a key and a text of JSON, which nothing here looks
// into: a new setting needs no new firmware.
//
//   The state has the header X-Kept: tag(). Another one than a page has
//   read: something changed.
//   GET  /api/kept   text/plain. A line of JSON:
//        {"store","tag","rev","from","used","max","saved","error"}
//        and one for each item: key, tab, rev, tab, value.
//        store: this list's name; a new or erased base station has another.
//        rev: of the last change, 0 before the first. from: what was read
//        from flash at this start. saved: all of it is in flash.
//   POST /api/kept?store=<store>[&read=<tag>]   text/plain: lines of key,
//        tab, value; without a value the key goes. All lines or none. 200 and
//        the line of JSON with "ok" and "was", the tag before it. 400 a line
//        it cannot take, or a key that is not the page's to write (kOwn); 409
//        another store, or, with "tag", something changed since the page read
//        its list with the tag read=, so it reads again first; 413 no room.
//
// A list that is saved is only in flash. One with a change that is not saved
// yet is in a block of the heap, as long as its items are. Where there is no
// room for that, or the flash cannot be read, a POST is refused with 503 and
// the list stays as it was.
//
// The last write of a key stands. Revs go on from the saved one, so after a
// power cut one can come again: tag() has a number of this start before it.
//
// In flash there are two copies. A save writes the older one, reads it back
// and gives it its head last, so a power cut leaves the old list or the new.
// The head has a checksum of its own: half of one is none, and only a whole
// one may say that a later firmware wrote the list, which stays untouched.
// The other copy is erased ahead: an erase stops both cores for 50 to 500 ms
// a block, a save's writes for about 40 ms.
//
// Never anything secret in here: GET has no password.
// No ESP-IDF or Arduino: test/test_kept.cpp. One task at a time.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../../firmware/src/lap_store.h"

namespace kept {

constexpr uint32_t kCopySize = 0x4000;      // each of the two, laps::kBlock at a time
constexpr size_t kMax = 12000;              // all items, with kItemHead for each
constexpr size_t kMaxBody = 2 * kMax;
constexpr size_t kKeyLen = 40, kValueLen = 2000;
constexpr unsigned kItems = 250;
constexpr size_t kItemHead = 8;
// Read at once from flash, with the cache off: the bytes of the radio's UART
// wait meanwhile, and it has room for only a few.
constexpr size_t kPiece = 512;
constexpr const char* kOwn[] = {"course"};   // checked and written by the base station: pages read them here
constexpr uint32_t kCalmMs = 5000;          // a save waits for this long without a change
constexpr uint32_t kLongestMs = 60000;      // but no longer than this
constexpr uint32_t kFailedMs = 10000;       // until it is tried again
constexpr size_t kTagLen = 20, kHeadLen = 280;   // tag() and head(), with the 0
// text(), with the 0. In it an item has three separators and a rev of ten digits at most, for its head.
constexpr size_t kTextLen = kHeadLen + kMax + kItems * (13 - kItemHead) + 1;

class Kept {
public:
    Kept() = default;
    ~Kept();
    Kept(const Kept&) = delete;
    Kept& operator=(const Kept&) = delete;
    // random: for the names of this start and of a new list. False without
    // storage: also where it cannot be read, or holds a later version's list,
    // so that neither is overwritten.
    bool begin(laps::Flash* flash, uint32_t random, uint32_t random2);
    bool works() const { return flash_; }

    void tag(char out[kTagLen]) const;
    size_t head(char out[kHeadLen], const char* was = nullptr) const;   // the line of JSON, without its end. was: the tag before a POST
    // The answer to a GET, ended by a 0: its length, or 0 where the flash cannot be read.
    size_t text(char out[kTextLen]) const;

    // A POST. JSON in out, the HTTP status back.
    int change(const char* store, const char* body, size_t n, uint32_t nowMs, char out[kHeadLen],
               const char* read = "");   // "": it was not said

    // For the base station's own code. The value of a key, ended by a 0, and
    // its length. -1 without it, and with *why where the list could not be
    // read, so that it may be there; else *why is null. Takes no memory.
    int get(const char* key, char out[kValueLen + 1], const char** why) const;
    // As a POST of one line, but for the keys only this code writes (kOwn)
    // too. value null or empty: the key goes. Null, or why not.
    const char* set(const char* key, const char* value, uint32_t nowMs);

    // Often. mayStop: both cores may stand still now. At most one erase or one save.
    void tick(uint32_t nowMs, bool mayStop);
    uint32_t rev() const { return rev_; }   // another one after each change
    // Saves what is not saved yet, now. Both cores stand still: 40 ms, or up to
    // 2 s when the other copy is not erased yet.
    void beforeRestart();

private:
    struct Head {
        uint8_t magic[4];
        uint32_t version, store, rev, size, hash;
        uint32_t whole;   // of all before it; here in every version
    };
    static constexpr uint32_t kBlocks = kCopySize / laps::kBlock;
    static_assert(sizeof(Head) + kMax <= kCopySize && kMax < 0x10000);

    enum class Found { Good, None, Leave };
    Found check(unsigned copy, Head* h) const;
    bool read(uint8_t* to) const;
    bool load(size_t at, void* to, size_t n) const;
    uint8_t* copyWith(size_t more, const char** why) const;
    void keep(uint8_t* items, size_t used, uint32_t nowMs);
    bool save();
    void countBlank();
    bool blank(uint32_t block);
    uint32_t spareAt() const { return (copy_ ^ 1) * kCopySize; }

    laps::Flash* flash_ = nullptr;
    // Only while they are not saved: each its rev, value's and key's length, key, value.
    uint8_t* items_ = nullptr;
    size_t used_ = 0;
    uint32_t store_ = 0, run_ = 0, rev_ = 0, from_ = 0;
    bool unsaved_ = false, failed_ = false;
    uint32_t changedMs_ = 0, sinceMs_ = 0, failedMs_ = 0;
    unsigned copy_ = 0;             // the one that holds the list
    uint32_t erased_ = 0;           // blocks of the other one
};

}  // namespace kept
