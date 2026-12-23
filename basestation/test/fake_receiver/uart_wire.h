// One direction of a UART, bit by bit, so that a byte heard at another speed
// than it was sent at is the same garbage as on the wire.
#pragma once

#include <stdint.h>

#include <deque>

class UartWire {
public:
    // Behind what is already on its way. When its start bit begins.
    int64_t send(int64_t nowNs, uint8_t b, uint32_t baud) {
        Sent s{freeNs_ > nowNs ? freeNs_ : nowNs, 1e9 / baud, b};
        freeNs_ = s.end();
        sent_.push_back(s);
        return s.at;
    }
    int64_t freeNs() const { return freeNs_; }
    bool atRest() const { return sent_.empty(); }   // all heard, and nothing on its way
    void clear() { sent_.clear(), freeNs_ = 0; }
    // Takes back what has not begun, for a sender whose speed changes.
    void recall(int64_t nowNs) {
        while (!sent_.empty() && sent_.back().at > nowNs) sent_.pop_back();
        freeNs_ = sent_.empty() ? 0 : sent_.back().end();
    }

    // The next byte that a receiver at this speed has got by nowNs, and when
    // its start bit began.
    bool hear(int64_t nowNs, uint32_t baud, uint8_t* out, int64_t* at = nullptr) {
        double bit = 1e9 / baud;
        int64_t start = nextLow();
        if (start < 0 || start + 9.5 * bit > nowNs) return false;
        uint8_t b = 0;
        for (int i = 0; i < 8; ++i) b |= (uint8_t)(high(start + (1.5 + i) * bit) << i);
        fromNs_ = start + (int64_t)(9.5 * bit) + 1;
        // Of the last one only the stop bit is left, which is as the line at rest.
        while (!sent_.empty() && sent_.front().end() - (int64_t)sent_.front().bitNs < fromNs_) sent_.pop_front();
        *out = b;
        if (at) *at = start;
        return true;
    }
    // What came before is not heard any more.
    void deafUntil(int64_t ns) { fromNs_ = ns; }

private:
    struct Sent {
        int64_t at;
        double bitNs;
        uint8_t b;
        int64_t end() const { return at + (int64_t)(10 * bitNs); }
        bool bit(int i) const { return i == 0 ? false : i > 8 ? true : b >> (i - 1) & 1; }
    };
    bool high(double ns) const {
        for (const Sent& s : sent_)
            if (ns >= (double)s.at && ns < s.at + 10 * s.bitNs) return s.bit((int)((ns - (double)s.at) / s.bitNs));
        return true;
    }
    int64_t nextLow() const {   // from fromNs_ on, -1 none
        for (const Sent& s : sent_)
            for (int i = 0; i < 10; ++i) {
                double from = s.at + i * s.bitNs;
                if (!s.bit(i) && from + s.bitNs > (double)fromNs_) return from > (double)fromNs_ ? (int64_t)from : fromNs_;
            }
        return -1;
    }
    std::deque<Sent> sent_;
    int64_t freeNs_ = 0, fromNs_ = 0;
};
