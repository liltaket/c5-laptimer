#include "ntp_logic.h"

#include <string.h>

#include "wall_time.h"

namespace ntp {
namespace {

constexpr int64_t kUnixSeconds = 2208988800LL;   // from 1900, where the protocol counts from, to 1970

uint32_t u32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

uint64_t u64(const uint8_t* p) { return (uint64_t)u32(p) << 32 | u32(p + 4); }

// A time of the protocol (seconds and 2^-32 s) in us since 1970. The seconds
// start again in 2036: small ones are from after that.
int64_t unixUs(const uint8_t* p) {
    int64_t s = u32(p);
    if (s < 0x80000000LL) s += 1LL << 32;
    return (s - kUnixSeconds) * 1000000 + (int64_t)((uint64_t)u32(p + 4) * 1000000 >> 32);
}

// A span of the protocol (seconds and 2^-16 s) in ms.
uint32_t spanMs(const uint8_t* p) { return (uint32_t)((uint64_t)u32(p) * 1000 >> 16); }

}  // namespace

void ask(uint64_t token, uint8_t out[kPacketBytes]) {
    memset(out, 0, kPacketBytes);
    out[0] = 4 << 3 | 3;   // version 4, a client
    for (int i = 0; i < 8; ++i) out[40 + i] = (uint8_t)(token >> (56 - 8 * i));
}

bool read(const uint8_t* p, size_t n, uint64_t token, int64_t sentUs, int64_t gotUs, Answer* out) {
    if (n < kPacketBytes || (p[0] & 7) != 4 || u64(p + 24) != token) return false;
    // Not set, or a server that asks to be left alone (stratum 0).
    if (p[0] >> 6 == 3 || p[1] == 0 || p[1] > 15 || !u64(p + 32) || !u64(p + 40)) return false;
    int64_t in = unixUs(p + 32), sent = unixUs(p + 40);
    int64_t there = sent - in, way = gotUs - sentUs - there;   // on the server, and on the way to and fro
    if (there < 0 || way < 0) return false;
    uint64_t error = (uint64_t)way / 2000 + spanMs(p + 4) / 2 + spanMs(p + 8) + 1;
    if (error > kMaxErrorMs) return false;
    out->utcUs = sent + way / 2;
    out->errorMs = (uint32_t)error;
    return true;
}

bool Schedule::step(int64_t nowUs, uint32_t address, bool busy) {
    if (address != address_) {
        address_ = address;
        atUs_ = nowUs + kSettleUs;
        pauseUs_ = kRetryUs;
    }
    if (!address_ || asking_ || busy || nowUs < atUs_) return false;
    asking_ = true;
    return true;
}

void Schedule::done(int64_t nowUs, bool answered) {
    asking_ = false;
    atUs_ = nowUs + (answered ? kEveryUs : pauseUs_);
    pauseUs_ = answered ? kRetryUs : pauseUs_ * 2 < kMaxPauseUs ? pauseUs_ * 2 : kMaxPauseUs;
}

bool Held::utc(int64_t nowUs, int64_t* utcMs, uint32_t* error) const {
    if (!known) return false;
    *utcMs = (utcUs + (nowUs - atUs)) / 1000;
    *error = errorMs + (uint32_t)((nowUs - atUs) / 1000 * walltime::kDriftPpm / 1000000);
    return true;
}

}  // namespace ntp
