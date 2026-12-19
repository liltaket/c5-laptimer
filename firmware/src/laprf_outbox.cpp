#include "laprf_outbox.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
// One outbox in the firmware: one lock. Held only for copies of a frame and
// index updates, never across a socket call.
static portMUX_TYPE outboxLock = portMUX_INITIALIZER_UNLOCKED;
#define LOCK() portENTER_CRITICAL(&outboxLock)
#define UNLOCK() portEXIT_CRITICAL(&outboxLock)
#else
#define LOCK()
#define UNLOCK()
#endif

namespace laprftcp {
namespace {

constexpr uint8_t kStart = 0x5A;
constexpr uint8_t kEscape = 0x5C;
constexpr uint16_t kTypePassing = 0xDA09;

// a is at or past b, in positions that wrap at 2^32.
bool reached(uint32_t a, uint32_t b) { return (int32_t)(a - b) >= 0; }

}  // namespace

bool frameType(const uint8_t* frame, size_t size, uint16_t* type) {
    if (size < 8 || frame[0] != kStart) return false;
    uint8_t header[6];   // length, CRC, type, unescaped
    size_t got = 0;
    for (size_t i = 1; i < size && got < sizeof header; ++i) {
        uint8_t b = frame[i];
        if (b == kEscape) {
            if (++i >= size) return false;
            b = (uint8_t)(frame[i] - 0x40);
        }
        header[got++] = b;
    }
    if (got < sizeof header) return false;
    *type = (uint16_t)(header[4] | (header[5] << 8));
    return true;
}

bool Outbox::push(const uint8_t* frame, size_t size, uint64_t nowUs) {
    uint16_t type;
    if (frameType(frame, size, &type) && type == kTypePassing) return pushPassing(frame, size, nowUs);
    LOCK();
    bool ok = open_ && queue(frame, size);
    UNLOCK();
    return ok;
}

// Lock held, client connected.
bool Outbox::queue(const uint8_t* data, size_t size) {
    if (size > kBytes - (head_ - tail_)) {
        overflow_ = true;
        ++stats_.overflows;
        return false;
    }
    size_t at = head_ % kBytes;
    size_t part = size < kBytes - at ? size : kBytes - at;
    memcpy(ring_ + at, data, part);
    memcpy(ring_, data + part, size - part);
    head_ += (uint32_t)size;
    return true;
}

bool Outbox::pushPassing(const uint8_t* frame, size_t size, uint64_t nowUs) {
    if (size > kPassingBytes) return false;
    LOCK();
    if (!open_ && !everOpen_) {
        UNLOCK();
        return false;   // nobody has asked for passings yet
    }
    retire();
    if (end_ - first_ == kPassings) {
        if (open_) {
            // The client has not taken eight passings: it is not reading.
            overflow_ = true;
            ++stats_.overflows;
            UNLOCK();
            return false;
        }
        // No client: keep the newest. Nothing is being sent while closed.
        ++first_;
        ++stats_.expired;
    }
    Passing& p = passings_[end_ % kPassings];
    p.atUs = nowUs;
    p.size = (uint8_t)size;
    memcpy(p.bytes, frame, size);
    p.state = kPending;
    if (open_ && queue(frame, size)) {
        p.state = kQueued;
        p.end = head_;
    }
    // Pending while open means the queue overflowed: the client is dropped
    // and the passing goes to the next one.
    ++end_;
    UNLOCK();
    return true;
}

// Lock held. Drops passings from the front that are done.
void Outbox::retire() {
    while (first_ != end_) {
        const Passing& p = passings_[first_ % kPassings];
        if (p.state == kPending || (p.state == kQueued && !reached(tail_, p.end))) break;
        ++first_;
    }
}

// Lock held, no passing being sent.
void Outbox::expireOld(uint64_t nowUs) {
    for (uint32_t i = first_; i != end_; ++i) {
        Passing& p = passings_[i % kPassings];
        if (p.state == kPending && nowUs - p.atUs > kPassingKeepUs) {
            p.state = kDone;
            ++stats_.expired;
        }
    }
    retire();
}

void Outbox::open(uint64_t nowUs) {
    LOCK();
    expireOld(nowUs);   // close() already dropped the old client's frames
    open_ = everOpen_ = true;
    overflow_ = false;
    resending_ = true;
    resendAt_ = first_;
    offset_ = 0;
    UNLOCK();
}

void Outbox::close() {
    LOCK();
    // Passings the old client did not get all of go to the next one.
    for (uint32_t i = first_; i != end_; ++i) {
        Passing& p = passings_[i % kPassings];
        if (p.state == kQueued && !reached(tail_, p.end)) p.state = kPending;
    }
    tail_ = head_;
    open_ = false;
    overflow_ = false;
    resending_ = false;
    offset_ = 0;
    retire();
    UNLOCK();
}

void Outbox::expire(uint64_t nowUs) {
    LOCK();
    if (!open_) expireOld(nowUs);
    UNLOCK();
}

Outbox::Result Outbox::pump(Send send, void* context) {
    for (;;) {
        LOCK();
        if (overflow_) {
            UNLOCK();
            return Result::Overflow;
        }
        retire();
        const uint8_t* data = nullptr;
        size_t size = 0;
        Passing* again = nullptr;
        if (resending_) {
            // Passings from before this client, in order, before anything
            // queued since. The first queued one ends them.
            if (reached(first_, resendAt_)) resendAt_ = first_;
            while (resendAt_ != end_ && passings_[resendAt_ % kPassings].state == kDone) ++resendAt_;
            if (resendAt_ != end_ && passings_[resendAt_ % kPassings].state == kPending) {
                again = &passings_[resendAt_ % kPassings];
                data = again->bytes + offset_;
                size = again->size - offset_;
            } else {
                resending_ = false;
            }
        }
        if (!again) {
            if (head_ == tail_) {
                UNLOCK();
                return Result::Idle;
            }
            size_t at = tail_ % kBytes;
            size = head_ - tail_;
            if (size > kBytes - at) size = kBytes - at;
            data = ring_ + at;
        }
        UNLOCK();
        // Neither side writes these bytes until they are marked sent.
        int n = send(context, data, size);
        if (n < 0) return Result::Failed;
        if (n == 0) return Result::Blocked;
        LOCK();
        if (again) {
            offset_ += (size_t)n;
            if (offset_ >= again->size) {
                again->state = kDone;
                ++stats_.resent;
                offset_ = 0;
                ++resendAt_;
            }
        } else {
            tail_ += (uint32_t)n;
        }
        UNLOCK();
        if ((size_t)n < size) return Result::Blocked;
    }
}

Outbox::Stats Outbox::stats() const {
    LOCK();
    Stats s = stats_;
    uint32_t pending = 0;
    for (uint32_t i = first_; i != end_; ++i) {
        const Passing& p = passings_[i % kPassings];
        pending += p.state == kPending || (p.state == kQueued && !reached(tail_, p.end));
    }
    s.pending = pending;
    UNLOCK();
    return s;
}

}  // namespace laprftcp
