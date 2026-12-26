// The latest passes, for the page (webui.cpp). A pass's number, from 1 in each
// start, is its place here and not stored: 512 passes in 4 kB. The caller
// locks. No ESP-IDF in here.
#pragma once

#include <stdint.h>

namespace webui {

struct Pass {
    uint32_t atMs;   // the peak, in milliseconds since boot
    uint16_t peak;
    uint8_t slot;
};
static_assert(sizeof(Pass) == 8, "a pass is as small as it can be");

template <unsigned Size>
class PassRing {
public:
    void add(const Pass& p) { ring_[next_++ % Size] = p; }
    // Those after number since that are still here, the oldest first and room
    // at most. *first: the number of out[0]. *last: that of the last one told,
    // to ask with the next time; the newest one's for a since from an earlier start.
    unsigned after(uint32_t since, Pass* out, unsigned room, uint32_t* first, uint32_t* last) const {
        *first = 0;
        *last = since < next_ ? since : next_ - 1;
        if (since >= next_) return 0;
        const uint32_t oldest = next_ > Size ? next_ - Size : 1;
        *first = since < oldest ? oldest : since + 1;
        unsigned n = 0;
        for (; n < room && *first + n < next_; ++n) out[n] = ring_[(*first + n) % Size];
        if (n) *last = *first + n - 1;
        return n;
    }

private:
    uint32_t next_ = 1;
    Pass ring_[Size] = {};
};

}  // namespace webui
