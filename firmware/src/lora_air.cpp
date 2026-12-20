#include "lora_air.h"

namespace air {

bool valid(const Modulation& m) {
    bool bw = m.bwHz == 203125 || m.bwHz == 406250 || m.bwHz == 812500 || m.bwHz == 1625000;
    return bw && m.sf >= 5 && m.sf <= 12;
}

uint32_t airtimeUs(const Modulation& m, size_t bytes) {
    if (!valid(m)) return 0;
    const int sf = m.sf, cr = 1, crc = 1, header = 1;   // CR 4/5, CRC on, explicit header
    // Payload symbols: the bits past what the first symbols carry, in
    // symbols of 4 * SF bits (4 * (SF - 2) from SF11), each CR + 4 long.
    int bits = 8 * (int)bytes + 16 * crc - 4 * sf + (sf >= 7 ? 8 : 0) + 20 * header;
    int perSymbol = 4 * (sf >= 11 ? sf - 2 : sf);
    int payload = bits > 0 ? (bits + perSymbol - 1) / perSymbol * (cr + 4) : 0;
    // Preamble, then 6.25 (SF5, SF6) or 4.25 symbols of sync, then 8 of header.
    double symbols = kPreambleSymbols + (sf <= 6 ? 6.25 : 4.25) + 8 + payload;
    double symbolUs = (double)(1u << sf) * 1e6 / m.bwHz;
    return (uint32_t)(symbols * symbolUs + 0.5);
}

float snrLimitDb(uint8_t sf) { return -2.5f * (sf - 4); }

int32_t Budget::leftUs(uint32_t nowMs) const {
    if (!started_) return leftUs_;
    uint32_t ms = nowMs - atMs_;
    int64_t v = (int64_t)leftUs_ + (int64_t)ms * 1000 / kShare;
    return v > kBudgetUs ? kBudgetUs : (int32_t)v;
}

void Budget::spend(uint32_t nowMs, uint32_t airUs) {
    int64_t v = (int64_t)leftUs(nowMs) - airUs;
    leftUs_ = v < -kBudgetUs ? -kBudgetUs : (int32_t)v;
    atMs_ = nowMs;
    started_ = true;
}

}  // namespace air
