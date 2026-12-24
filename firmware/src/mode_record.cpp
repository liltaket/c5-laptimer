#include "mode_record.h"

namespace modes {
namespace {

using laps::Kind;
using laps::Record;

constexpr unsigned kNoPct = 127, kCharging = 128;
constexpr int kMvFrom = 2300, kMvStep = 10, kTempFrom = -100;

int within(int v, int low, int high) { return v < low ? low : v > high ? high : v; }

}  // namespace

Record record(Kind kind, uint16_t start, uint32_t ms, const Now& now) {
    const Battery& b = now.battery;
    Record r;
    r.kind = kind;
    r.start = start;
    r.ms = ms;
    r.low = (uint8_t)now.mode;
    if (kind == Kind::Mode) r.more = (uint8_t)((uint8_t)now.why | (now.seat & 7) << 5);
    else r.more = now.savings;
    r.number = (uint16_t)((b.pct < 0 ? kNoPct : (unsigned)within(b.pct, 0, 100)) | (b.charging ? kCharging : 0));
    const int mv = b.mv ? within((b.mv - kMvFrom) / kMvStep, 1, 255) : 0;
    const int temp = b.haveTemp ? within(b.tempC - kTempFrom, 1, 255) : 0;
    r.value = (uint16_t)(mv | temp << 8);
    return r;
}

Now nowOf(const Record& r) {
    Now n;
    n.mode = r.low <= kLastMode ? (Mode)r.low : Mode::Unknown;
    if (r.kind == Kind::Battery) {
        n.savings = r.more;
    } else {
        n.why = (r.more & 31) <= kLastWhy ? (Why)(r.more & 31) : Why::None;
        n.seat = r.more >> 5;
    }
    Battery& b = n.battery;
    if (r.value & 0xFF) b.mv = (uint16_t)(kMvFrom + (r.value & 0xFF) * kMvStep);
    if (r.value >> 8) b.haveTemp = true, b.tempC = (r.value >> 8) + kTempFrom;
    if ((r.number & 127) != kNoPct) b.pct = r.number & 127;
    b.charging = r.number & kCharging;
    return n;
}

}  // namespace modes
