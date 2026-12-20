#include "modem_frame.h"

#include <string.h>

namespace modem {

uint8_t crc8(const uint8_t* data, size_t n, uint8_t crc) {
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (uint8_t)(crc & 0x80 ? (crc << 1) ^ 0xD5 : crc << 1);
    }
    return crc;
}

size_t encode(uint8_t type, const uint8_t* data, size_t n, uint8_t* out, size_t cap) {
    if (n > kMaxData || cap < n + 4) return 0;
    out[0] = kSync;
    out[1] = type;
    out[2] = (uint8_t)n;
    if (n) memcpy(out + 3, data, n);
    out[3 + n] = crc8(out + 1, n + 2);
    return n + 4;
}

bool Parser::feed(uint8_t b, uint32_t nowMs) {
    if (state_ != kWaitSync && nowMs - lastMs_ > kGapMs) {
        ++bad_;
        state_ = kWaitSync;
    }
    lastMs_ = nowMs;
    switch (state_) {
    case kWaitSync:
        if (b == kSync) state_ = kType;
        return false;
    case kType:
        type_ = b;
        state_ = kLength;
        return false;
    case kLength:
        if (b > kMaxData) {
            ++bad_;
            state_ = b == kSync ? kType : kWaitSync;
            return false;
        }
        len_ = b;
        got_ = 0;
        state_ = len_ ? kData : kCrc;
        return false;
    case kData:
        data_[got_++] = b;
        if (got_ == len_) state_ = kCrc;
        return false;
    case kCrc: {
        state_ = kWaitSync;
        uint8_t head[2] = {type_, len_};
        if (crc8(data_, len_, crc8(head, 2)) == b) return true;
        ++bad_;
        return false;
    }
    }
    return false;
}

}  // namespace modem
