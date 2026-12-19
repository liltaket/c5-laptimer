#include "lora_packet.h"

#include <string.h>

namespace lorapkt {

size_t encode(uint8_t type, uint16_t seq, const uint8_t* body, size_t len, uint8_t* out, size_t cap) {
    if (len > kMaxBody || cap < kHeader + len) return 0;
    out[0] = kMagic;
    out[1] = kVersion;
    out[2] = type;
    out[3] = (uint8_t)seq;
    out[4] = (uint8_t)(seq >> 8);
    out[5] = (uint8_t)len;
    if (len) memcpy(out + kHeader, body, len);
    return kHeader + len;
}

bool decode(const uint8_t* data, size_t size, Packet& out) {
    if (size < kHeader || data[0] != kMagic || data[1] != kVersion) return false;
    size_t len = data[5];
    if (len > kMaxBody || kHeader + len != size) return false;
    out.type = data[2];
    out.seq = (uint16_t)(data[3] | (data[4] << 8));
    out.len = (uint8_t)len;
    memcpy(out.body, data + kHeader, len);
    return true;
}

}  // namespace lorapkt
