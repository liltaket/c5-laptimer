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

size_t encodeRadio(const Radio& r, uint8_t* out) {
    for (int i = 0; i < 4; ++i) out[i] = (uint8_t)(r.khz >> (8 * i));
    out[4] = (uint8_t)r.dbm;
    out[5] = r.mod.sf;
    for (int i = 0; i < 4; ++i) out[6 + i] = (uint8_t)(r.mod.bwHz >> (8 * i));
    return kRadioBytes;
}

bool decodeRadio(const uint8_t* data, size_t n, Radio* out) {
    if (n != kRadioBytes) return false;
    Radio r;
    for (int i = 0; i < 4; ++i) r.khz |= (uint32_t)data[i] << (8 * i);
    r.dbm = (int8_t)data[4];
    r.mod.sf = data[5];
    r.mod.bwHz = 0;
    for (int i = 0; i < 4; ++i) r.mod.bwHz |= (uint32_t)data[6 + i] << (8 * i);
    if (r.dbm < kMinTxDbm || r.dbm > kMaxTxDbm || !air::valid(r.mod)) return false;
    // The channel's edges, in Hz: half the bandwidth either side.
    uint64_t hz = (uint64_t)r.khz * 1000, half = r.mod.bwHz / 2;
    if (hz < (uint64_t)kBandLowKhz * 1000 + half || hz + half > (uint64_t)kBandHighKhz * 1000) return false;
    *out = r;
    return true;
}

bool LoaderCommand::feed(uint8_t b) {
    static const uint8_t kBytes[] = {0xEC, 0x04, 0x32, 0x62, 0x6C, 0x0A};
    matched_ = b == kBytes[matched_] ? (uint8_t)(matched_ + 1) : (b == kBytes[0] ? 1 : 0);
    if (matched_ < sizeof kBytes) return false;
    matched_ = 0;
    return true;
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
