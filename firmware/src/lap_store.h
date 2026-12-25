// Each pass on flash, so that it is there after a power loss: a ring of
// 4 kB blocks, the oldest going first. Also when each round began and ended,
// and what the time was, so that the laps can be put in a round and on a day.
//
// A block is a header and 255 records of 16 bytes, little endian:
//   header  0 "C5LP", 4 version (2), 6 the area's id (2), 8 number (4), 12 CRC-32
//   record  0 start (2, c5lt::bootId()), 2 number (2), 4 the timer's ms (4),
//           8 value (2), 10 kind << 4 | low, 11 more, 12 CRC-32
// The header is written only once the block has been erased, with a number one
// above the block's before it: a block without one is never read, whatever it
// holds. A record's CRC is over its block's number too. One that was cut short
// or read back wrong fails it, and is passed over.
//
//   kind          number         ms            value              low     more
//   Pass          its number     its peak      peak signal |      seat    MHz bits
//                                             MHz bits 0-3 << 12         4-11
//                 (4096 is added to those 12 bits; all 0: the channel is not known)
//   RoundStart    the round's    its start     minLapDs |         rules   laps
//                                              mins << 10        (1 timed, 2 holeshot, 4 final)
//   RoundEnd      the round's    its end       0                  0       0
//   Date          UTC at ms, whole seconds: low half in number,   0       source
//                                high half in value
//   Cleared       0              the place     0                  0       0
//   LoanStart     0              when          0                  0       0
//   LoanEnd       0              when          0                  0       0
//
//   From, Owner   only in a copy (basestation/common/lap_copy.h)
//
// The timer's power modes lie in an area of their own, with Dates among them:
//   Mode, Battery                                                 mode_record.h
//
// A start begins without a loan: one that goes on over it is said again.
//
// The id is a random number from when the area was first used: a place
// (below) names one record of one area for ever.
//
// Cleared: every record up to that place is forgotten, from the moment this
// one is written. Then they are overwritten with zeros where they lie, which
// needs no erase: wipeSome().
//
// Nothing runs while the flash inside the chip is written or erased, the scan
// neither. On a timer, writes of up to 256 bytes did not show in the scan's
// longest round, and an erase stopped it for 15 to 22 ms. The data sheet
// allows 500 for a block, when worn or cold. So write() never erases: it uses
// blocks that eraseOne() made ready in a quiet moment.
//
// No ESP-IDF in here: test/test_lap_store.cpp. Where the area is and how
// large: lap_flash.cpp. One task at a time.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "race_logic.h"

namespace laps {

constexpr uint32_t kBlock = 4096;
constexpr unsigned kRecord = 16;
constexpr unsigned kPerBlock = kBlock / kRecord - 1;
constexpr unsigned kMinBlocks = 4, kMaxBlocks = 64;
constexpr uint16_t kVersion = 1;
constexpr uint16_t kAreas = 0x3FFF;   // an id is 1 to this

// The area alone: its first byte is 0. It refuses anything beyond its end.
class Flash {
public:
    virtual ~Flash() {}
    virtual uint32_t size() const = 0;
    virtual bool read(uint32_t at, void* out, size_t n) = 0;
    virtual bool write(uint32_t at, const void* p, size_t n) = 0;   // can only clear bits
    virtual bool erase(uint32_t at) = 0;                            // one block
};

enum class Kind : uint8_t { None = 0, Pass = 1, RoundStart = 2, RoundEnd = 3, Date = 4, Cleared = 5, LoanStart = 6, LoanEnd = 7, From = 8, Mode = 9, Battery = 10, Owner = 11 };

struct Record {
    Kind kind = Kind::None;
    uint8_t low = 0;      // 0-15
    uint8_t more = 0;
    uint16_t start = 0;
    uint16_t number = 0;
    uint16_t value = 0;
    uint32_t ms = 0;
};
inline bool operator==(const Record& a, const Record& b) {
    return a.kind == b.kind && a.low == b.low && a.more == b.more && a.start == b.start && a.number == b.number &&
           a.value == b.value && a.ms == b.ms;
}

// Where a record is: larger is later, and it never comes back. 0: none.
// Its last byte is 0 to 254, and the one after 254 is 0 again.
using Place = uint32_t;
struct Placed {
    Place at = 0;
    Record r;
};
constexpr Place after(Place at) { return at + (at % 256 == kPerBlock - 1 ? 2 : 1); }

class Store {
public:
    enum class Wrote : uint8_t { Yes, NoRoom, Failed };

    // Finds what is there. False if the area cannot be read or used: nothing
    // is then written or erased. random: the id's, if the area has none yet.
    bool begin(Flash& flash, uint32_t random);
    bool ready() const { return flash_; }

    // The next record. NoRoom: no block is ready, see eraseOne(). Failed: it
    // did not read back as written, in several places.
    Wrote write(const Record& r);
    // How many records fit before a block must be erased.
    unsigned room() const { return ready_ * kPerBlock + (kPerBlock - used_); }

    // Whether fewer than ahead blocks are ready.
    bool wantsErase(unsigned ahead) const;
    // Erases the oldest block and makes it ready. False: it failed, or none
    // is left to erase.
    bool eraseOne();

    uint16_t area() const { return area_; }
    // The last place something was written to, 0: none yet.
    Place newest() const { return begun_ && used_ ? now_ * 256 + used_ - 1 : 0; }

    // From now on nothing up to this place is given out (Yes, also when there
    // is nothing). It is gone for good once clearing() is false: that takes
    // wipeSome()s, each one write at most. False: a write went wrong.
    Wrote clear(Place upTo, uint16_t start);
    bool clearing() const { return flash_ && lowest() <= cleared_; }
    bool wipeSome();

    // The newest record before this place (0: the newest of all), and where it
    // is: 1. 0: there is none. -1: that could not be read. A Cleared one too:
    // whoever has a copy is to forget the same.
    int before(Place* at, Record* out);
    // As many of them as lie side by side and are of one start, at most n, the
    // newest first: the first at *first, each next one at the place before.
    // -1: not all of that could be read.
    int run(Place at, Record* out, unsigned n, Place* first);
    // Every whole record there is, a forgotten one too, the oldest first, with
    // its place; or of the block that begins at this place. False: it could
    // not be read.
    bool all(void (*f)(void* me, Place at, const Record& r), void* me, Place block = 0);
    // Overwrites one of them. False: it did not take it.
    bool blank(Place at);
    // Whether the next record is the first of its block.
    bool blockNext() const { return used_ == kPerBlock || !used_; }
    unsigned blocks() const { return blocks_; }
    // Whether the next block to be written costs the oldest its records, or one has.
    bool full() const { return oldest_ > blocks_ + 1 || now_ + 1 >= oldest_ + blocks_ - 1; }

    unsigned passes() const;   // held, without the cleared ones
    bool has(uint16_t start);   // any record of it, a cleared one too

    uint32_t failures() const { return failures_; }   // reads, writes and erases that went wrong

private:
    unsigned block(uint32_t number) const { return number % blocks_; }
    // The first place that may still have to be overwritten.
    Place lowest() const { return wipe_ > oldest_ * 256 ? wipe_ : oldest_ * 256; }
    bool wipe(unsigned looks, bool alsoWrite);
    bool count(uint32_t number);
    template <class F>
    bool each(uint32_t number, F f);
    bool begun(uint32_t number, bool* error);
    bool makeReady(uint32_t number);
    bool put(unsigned slot, const Record& r);

    Flash* flash_ = nullptr;
    unsigned blocks_ = 0;
    // Blocks are named by their number; number % blocks_ is where one lies.
    uint32_t oldest_ = 0, now_ = 0;   // the oldest held, and the one written to
    unsigned used_ = 0;               // slots taken in it
    unsigned ready_ = 0;              // blocks after it, erased and with their header
    bool begun_ = false;              // the area has our blocks
    uint16_t area_ = 0;
    Place cleared_ = 0;               // forgotten up to here
    Place wipe_ = 0;                  // and overwritten before this one
    uint32_t failures_ = 0;
    uint8_t passes_[kMaxBlocks] = {};   // in each block, by where it lies
};

// A pass, a round and a time as records, and back.
// mhz: the seat's channel then, 0 if not known.
Record passRecord(uint16_t start, uint16_t id, uint8_t seat, uint32_t ms, uint16_t peak, uint16_t mhz);
uint16_t peakOf(const Record& pass);
uint16_t mhzOf(const Record& pass);
Record loanRecord(uint16_t start, uint32_t ms, bool lent);
Record roundRecord(uint16_t start, const racelogic::Round& r, bool end);
racelogic::Round roundOf(const Record& roundStart);   // all but its end
// utcMs at nowMs; source: walltime::From. False before 1970 or after 2106.
bool dateRecord(uint16_t start, uint32_t nowMs, int64_t utcMs, uint8_t source, Record* out);
int64_t utcOf(const Record& date);   // ms since 1970 at date.ms
// How far two dates of one start are from saying the same; more than
// kDateMovedMs is another time.
constexpr int64_t kDateMovedMs = 2000;
int64_t apart(const Record& a, const Record& b);

}  // namespace laps
