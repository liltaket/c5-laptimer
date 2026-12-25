#include "lap_store.h"

#include <string.h>

#include "channels.h"

namespace laps {
namespace {

constexpr uint8_t kMagic[4] = {'C', '5', 'L', 'P'};
constexpr unsigned kTries = 3;   // places a record is written to before it fails
constexpr unsigned kMhzOver = 4096;
static_assert(channels::kMinMhz > kMhzOver && channels::kMaxMhz < 2 * kMhzOver, "a channel is this and 12 bits");

void put16(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
void put32(uint8_t* p, uint32_t v) { put16(p, v), put16(p + 2, v >> 16); }
uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t get32(const uint8_t* p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }

uint32_t crc32(const uint8_t* p, size_t n, uint32_t number) {
    uint32_t c = ~number;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; ++i) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0);
    }
    return ~c;
}

bool allSet(const uint8_t* p, size_t n) {
    while (n--)
        if (*p++ != 0xFF) return false;
    return true;
}

void header(uint16_t area, uint32_t number, uint8_t (&out)[kRecord]) {
    memcpy(out, kMagic, 4);
    put16(out + 4, kVersion);
    put16(out + 6, area);
    put32(out + 8, number);
    put32(out + 12, crc32(out, 12, 0));
}

// The block's number, or 0; and its area's id.
uint32_t numberOf(const uint8_t (&h)[kRecord], uint16_t* area) {
    *area = get16(h + 6);
    if (memcmp(h, kMagic, 4) || get16(h + 4) != kVersion || get32(h + 12) != crc32(h, 12, 0)) return 0;
    return get32(h + 8);
}

// What stands in a record's place in the block with this number. Kind::None: nothing whole.
Record decode(const uint8_t* b, uint32_t block) {
    Record r;
    const uint8_t kind = b[10] >> 4;
    if (get32(b + 12) != crc32(b, 12, block) || kind < (uint8_t)Kind::Pass || kind > (uint8_t)Kind::Owner) return r;
    r.kind = (Kind)kind;
    r.low = b[10] & 15;
    r.more = b[11];
    r.start = get16(b);
    r.number = get16(b + 2);
    r.ms = get32(b + 4);
    r.value = get16(b + 8);
    return r;
}

}  // namespace

// Every place in the block: f(slot, whether nothing was written there, the record).
template <class F>
bool Store::each(uint32_t number, F f) {
    uint8_t b[8 * kRecord];
    for (unsigned at = 0; at <= kPerBlock; at += 8) {
        if (!flash_->read(block(number) * kBlock + at * kRecord, b, sizeof b)) return false;
        for (unsigned i = 0; i < 8; ++i)
            if (at + i) f(at + i - 1, allSet(b + i * kRecord, kRecord), decode(b + i * kRecord, number));
    }
    return true;
}

// Whether anything has been written in a block with its header.
bool Store::begun(uint32_t number, bool* error) {
    uint8_t b[128];
    for (uint32_t at = 0; at < kBlock; at += sizeof b) {
        if (!flash_->read(block(number) * kBlock + at, b, sizeof b)) return *error = true, false;
        const size_t skip = at ? 0 : kRecord;
        if (!allSet(b + skip, sizeof b - skip)) return true;
    }
    return false;
}

bool Store::begin(Flash& flash, uint32_t random) {
    *this = Store();
    const uint32_t size = flash.size();
    if (size % kBlock || size / kBlock < kMinBlocks || size / kBlock > kMaxBlocks) return false;
    flash_ = &flash;
    blocks_ = size / kBlock;
    auto fail = [&] { return flash_ = nullptr, ++failures_, false; };

    // The newest block, and back from it as long as the numbers go on.
    uint32_t last = 0;
    uint8_t h[kRecord];
    for (unsigned i = 0; i < blocks_; ++i) {
        if (!flash.read(i * kBlock, h, sizeof h)) return fail();
        uint16_t area;
        const uint32_t n = numberOf(h, &area);
        if (n && block(n) == i && n > last) last = n, area_ = area;
    }
    if (!last) {   // none of it is ours: all is to be erased first
        area_ = (uint16_t)(random % kAreas + 1);
        now_ = blocks_;
        oldest_ = now_ + 1;
        used_ = kPerBlock;
        return true;
    }
    oldest_ = last;
    while (oldest_ > 1 && last - oldest_ + 1 < blocks_) {
        if (!flash.read(block(oldest_ - 1) * kBlock, h, sizeof h)) return fail();
        uint16_t area;
        if (numberOf(h, &area) != oldest_ - 1 || area != area_) break;
        --oldest_;
    }
    bool error = false;
    now_ = last;
    while (now_ > oldest_ && !begun(now_, &error) && !error) --now_;
    if (error) return fail();
    ready_ = last - now_;
    begun_ = true;

    for (uint32_t n = oldest_; n <= now_; ++n) {
        const bool read = each(n, [&](unsigned slot, bool blank, const Record& r) {
            if (!blank && n == now_) used_ = slot + 1;
            if (r.kind == Kind::Pass) ++passes_[block(n)];
            if (r.kind == Kind::Cleared && r.ms > cleared_) cleared_ = r.ms;
        });
        if (!read) return fail();
    }
    for (uint32_t n = oldest_; n <= now_ && n <= cleared_ / 256; ++n)
        if (!count(n)) return fail();
    if (!wipe(~0u, false)) return fail();
    return true;
}

bool Store::put(unsigned slot, const Record& r) {
    uint8_t b[kRecord], back[kRecord];
    put16(b, r.start);
    put16(b + 2, r.number);
    put32(b + 4, r.ms);
    put16(b + 8, r.value);
    b[10] = (uint8_t)((uint8_t)r.kind << 4 | (r.low & 15));
    b[11] = r.more;
    put32(b + 12, crc32(b, 12, now_));
    const uint32_t at = block(now_) * kBlock + (slot + 1) * kRecord;
    return flash_->write(at, b, sizeof b) && flash_->read(at, back, sizeof back) && !memcmp(b, back, sizeof b);
}

// The passes of a block that are not forgotten.
bool Store::count(uint32_t number) {
    unsigned n = 0;
    const bool read = number < cleared_ / 256 || each(number, [&](unsigned slot, bool, const Record& r) {
        n += r.kind == Kind::Pass && number * 256 + slot > cleared_;
    });
    passes_[block(number)] = (uint8_t)n;
    return read;
}

Store::Wrote Store::write(const Record& r) {
    if (!flash_) return Wrote::Failed;
    for (unsigned i = 0; i < kTries; ++i) {
        if (used_ == kPerBlock) {
            if (!ready_) return Wrote::NoRoom;
            --ready_;
            ++now_;
            used_ = 0;
            begun_ = true;
        }
        if (put(used_++, r)) {
            if (r.kind == Kind::Pass) ++passes_[block(now_)];
            return Wrote::Yes;
        }
        ++failures_;
        // If it stands there all the same, whole, it would be there twice.
        const uint32_t at = block(now_) * kBlock + used_ * kRecord;
        uint8_t b[kRecord];
        if (flash_->read(at, b, sizeof b) && decode(b, now_).kind == Kind::None) continue;
        memset(b, 0, sizeof b);
        flash_->write(at, b, sizeof b);
    }
    return Wrote::Failed;
}

bool Store::wantsErase(unsigned ahead) const {
    if (!flash_) return false;
    const unsigned most = blocks_ - 1;   // the one written to stays
    return ready_ < (ahead < most ? ahead : most);
}

bool Store::makeReady(uint32_t number) {
    const uint32_t at = block(number) * kBlock;
    bool error = false;
    uint8_t h[kRecord], back[kRecord];
    if (!flash_->erase(at)) return false;
    // The whole of it, its header's place too.
    if (!flash_->read(at, back, sizeof back) || !allSet(back, sizeof back) || begun(number, &error) || error) return false;
    header(area_, number, h);
    return flash_->write(at, h, sizeof h) && flash_->read(at, back, sizeof back) && !memcmp(h, back, sizeof h);
}

bool Store::eraseOne() {
    if (!flash_ || ready_ + 1 >= blocks_) return false;
    const uint32_t number = now_ + ready_ + 1;
    // What lies there goes now, even if the erase stops half way.
    if (number - oldest_ >= blocks_) oldest_ = number - blocks_ + 1;
    passes_[block(number)] = 0;
    if (!makeReady(number)) return ++failures_, false;
    ++ready_;
    return true;
}

Store::Wrote Store::clear(Place upTo, uint16_t start) {
    if (!flash_) return Wrote::Failed;
    if (upTo > newest()) upTo = newest();
    if (upTo <= cleared_) return Wrote::Yes;
    Record r;
    r.kind = Kind::Cleared;
    r.start = start;
    r.ms = upTo;
    const Wrote w = write(r);
    if (w != Wrote::Yes) return w;
    wipe_ = clearing() || !cleared_ ? lowest() : after(cleared_);
    cleared_ = upTo;
    for (uint32_t n = oldest_; n <= upTo / 256; ++n)
        if (!count(n)) ++failures_;
    return Wrote::Yes;
}

// Goes on over what is zeros already, for so many pages, and up to the first
// that is not: that one it overwrites, or stops at. False: read or written wrong.
bool Store::wipe(unsigned looks, bool alsoWrite) {
    constexpr unsigned kPage = 256;   // written at once
    static_assert(kPage % kRecord == 0 && kBlock % kPage == 0, "whole records");
    while (clearing() && looks--) {
        const Place from = lowest();
        const unsigned slot = from % 256;
        unsigned end = (slot + 1) / (kPage / kRecord) * (kPage / kRecord) + kPage / kRecord - 1;   // of this page
        const Place last = from - slot + end - 1;
        if (last > cleared_) end = cleared_ % 256 + 1;
        uint8_t b[kPage];
        const uint32_t at = block(from / 256) * kBlock + (slot + 1) * kRecord;
        const size_t n = (end - slot) * kRecord;
        auto zeros = [&] {
            for (size_t i = 0; i < n; ++i)
                if (b[i]) return false;
            return true;
        };
        if (!flash_->read(at, b, n)) return false;
        const bool done = zeros();
        if (!done) {
            if (!alsoWrite) return true;
            memset(b, 0, n);
            if (!flash_->write(at, b, n) || !flash_->read(at, b, n) || !zeros()) return false;
        }
        wipe_ = after(from - slot + end - 1);
        if (!done) return true;
    }
    return true;
}

bool Store::wipeSome() { return wipe(16, true) || (++failures_, false); }

int Store::before(Place* at, Record* out) {
    if (!flash_) return -1;
    uint32_t number = now_;
    unsigned slot = used_;
    if (*at) {
        const uint32_t n = *at / 256;
        if (n < number || (n == number && *at % 256 < slot)) number = n, slot = *at % 256;
    }
    for (;;) {
        if (number < oldest_) return 0;
        while (slot--) {
            const Place place = number * 256 + slot;
            if (place <= cleared_) return 0;
            uint8_t b[kRecord];
            if (!flash_->read(block(number) * kBlock + (slot + 1) * kRecord, b, sizeof b)) return ++failures_, -1;
            *out = decode(b, number);
            if (out->kind != Kind::None) return *at = place, 1;
        }
        --number;
        slot = kPerBlock;
    }
}

int Store::run(Place at, Record* out, unsigned n, Place* first) {
    unsigned k = 0;
    for (Place last = 0; k < n; ++k) {
        const int got = before(&at, &out[k]);
        if (got < 0) return -1;
        if (!got || (k && (after(at) != last || out[k].start != out[0].start))) break;
        if (!k) *first = at;
        last = at;
    }
    return (int)k;
}

bool Store::all(void (*f)(void* me, Place at, const Record& r), void* me, Place block) {
    if (flash_)
        for (uint32_t n = block ? block / 256 : oldest_; n <= (block ? block / 256 : now_); ++n)
            if (!each(n, [&](unsigned slot, bool, const Record& r) {
                    if (r.kind != Kind::None) f(me, n * 256 + slot, r);
                }))
                return ++failures_, false;
    return flash_;
}

bool Store::blank(Place at) {
    const uint8_t zeros[kRecord] = {};
    uint8_t back[kRecord];
    const uint32_t to = block(at / 256) * kBlock + (at % 256 + 1) * kRecord;
    return (flash_ && flash_->write(to, zeros, sizeof zeros) && flash_->read(to, back, sizeof back) && !memcmp(back, zeros, sizeof back)) ||
           (++failures_, false);
}

unsigned Store::passes() const {
    unsigned n = 0;
    if (flash_)
        for (uint32_t b = oldest_; b <= now_; ++b) n += passes_[block(b)];
    return n;
}

bool Store::has(uint16_t start) {
    bool found = false;
    if (flash_)
        for (uint32_t n = oldest_; n <= now_ && !found; ++n)
            each(n, [&](unsigned, bool, const Record& r) { found |= r.kind != Kind::None && r.start == start; });
    return found;
}

Record passRecord(uint16_t start, uint16_t id, uint8_t seat, uint32_t ms, uint16_t peak, uint16_t mhz) {
    Record r;
    r.kind = Kind::Pass;
    r.low = seat;
    r.start = start;
    r.number = id;
    const unsigned mhz12 = mhz & kMhzOver ? mhz & 0xFFF : 0;
    r.value = (uint16_t)((peak < 0xFFF ? peak : 0xFFF) | mhz12 << 12);
    r.more = (uint8_t)(mhz12 >> 4);
    r.ms = ms;
    return r;
}

uint16_t peakOf(const Record& r) { return r.value & 0xFFF; }

uint16_t mhzOf(const Record& r) {
    const unsigned mhz12 = (unsigned)r.more << 4 | r.value >> 12;
    return (uint16_t)(mhz12 ? kMhzOver | mhz12 : 0);
}

Record loanRecord(uint16_t start, uint32_t ms, bool lent) {
    Record r;
    r.kind = lent ? Kind::LoanStart : Kind::LoanEnd;
    r.start = start;
    r.ms = ms;
    return r;
}

Record roundRecord(uint16_t start, const racelogic::Round& round, bool end) {
    Record r;
    r.kind = end ? Kind::RoundEnd : Kind::RoundStart;
    r.start = start;
    r.number = round.n;
    r.ms = end ? round.endMs : round.startMs;
    if (end) return r;
    r.low = (uint8_t)((round.endBy == racelogic::EndBy::Time ? 1 : 0) | (round.holeshot ? 2 : 0) | (round.final ? 4 : 0));
    r.more = round.laps;
    r.value = (uint16_t)((round.minLapDs & 0x3FF) | round.mins << 10);
    return r;
}

racelogic::Round roundOf(const Record& r) {
    racelogic::Round round;
    round.n = r.number;
    round.startMs = r.ms;
    round.endBy = r.low & 1 ? racelogic::EndBy::Time : racelogic::EndBy::Laps;
    round.holeshot = r.low & 2;
    round.final = r.low & 4;
    round.laps = r.more;
    round.minLapDs = r.value & 0x3FF;
    round.mins = (uint8_t)(r.value >> 10);
    return round;
}

bool dateRecord(uint16_t start, uint32_t nowMs, int64_t utcMs, uint8_t source, Record* out) {
    // On a whole second, so that the seconds are enough.
    const uint32_t over = (uint32_t)(utcMs % 1000);
    const int64_t s = utcMs / 1000;
    if (utcMs < 0 || s > 0xFFFFFFFFll || nowMs < over) return false;
    *out = Record();
    out->kind = Kind::Date;
    out->start = start;
    out->ms = nowMs - over;
    out->number = (uint16_t)s;
    out->value = (uint16_t)(s >> 16);
    out->more = source;
    return true;
}

int64_t utcOf(const Record& d) { return (int64_t)(d.number | (uint32_t)d.value << 16) * 1000; }

int64_t apart(const Record& a, const Record& b) {
    const int64_t d = (utcOf(a) - a.ms) - (utcOf(b) - b.ms);
    return d < 0 ? -d : d;
}

}  // namespace laps
