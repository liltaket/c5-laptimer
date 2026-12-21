#include "power_logic.h"

namespace powerlogic {

hw::Charge charge(uint8_t reg0b) {
    static const hw::Charge kStates[4] = {hw::Charge::None, hw::Charge::Pre, hw::Charge::Fast, hw::Charge::Done};
    return kStates[(reg0b >> 3) & 3];
}

Battery battery(const Registers& r) {
    int mv = batteryMv(r.bat);
    if (mv < kNoBatteryMv) return Battery::Missing;
    if (onBattery(r.status) || mv < kSurelyFittedMv) return Battery::Fitted;   // running from it, or not full
    hw::Charge c = charge(r.status);
    if ((c == hw::Charge::Pre || c == hw::Charge::Fast) && chargeMa(r.charge) >= kFittedChargeMa) return Battery::Fitted;
    return Battery::Unsure;
}

int percent(int mv) {
    // Resting voltage of a typical cell (mV) against charge (%).
    static const struct {
        int mv, pct;
    } kCurve[] = {{3300, 0}, {3500, 5}, {3600, 10}, {3700, 20}, {3750, 30}, {3800, 40},
                  {3850, 50}, {3900, 60}, {3950, 70}, {4000, 80}, {4100, 90}, {4200, 100}};
    constexpr int kPoints = sizeof kCurve / sizeof kCurve[0];
    if (mv <= kCurve[0].mv) return 0;
    for (int i = 1; i < kPoints; ++i) {
        if (mv <= kCurve[i].mv) {
            int span = kCurve[i].mv - kCurve[i - 1].mv;
            return kCurve[i - 1].pct + ((mv - kCurve[i - 1].mv) * (kCurve[i].pct - kCurve[i - 1].pct) + span / 2) / span;
        }
    }
    return 100;
}

bool valid(const hw::PowerSettings& s) {
    return s.maxMa >= kMinChargeMa && s.maxMa <= kMaxChargeMa && s.fullMv >= kMinFullMv && s.fullMv <= kMaxFullMv;
}

hw::PowerSettings stepped(const hw::PowerSettings& s) {
    hw::PowerSettings out = s;
    out.maxMa = (uint16_t)(s.maxMa / 64 * 64);
    if (s.fullMv >= 3840) out.fullMv = (uint16_t)(3840 + (s.fullMv - 3840) / 16 * 16);
    return out;
}

void describe(const Registers* r, int poeMv, const Context& c, hw::Power& out) {
    out = hw::Power();
    out.settings = c.settings;
    out.turningOff = c.turningOff;
    out.tempC = c.tempC;
    out.cold = c.cold;
    out.hot = c.hot;
    if (poeMv >= 0) out.poeMv.set(poeMv);
    bool poe = poeMv >= kPoePresentMv;
    if (poe) out.source = hw::Source::Poe;
    if (!r) return;
    bool onBat = onBattery(r->status);
    if (!onBat) out.vbusMv.set(busMv(r->bus));
    out.sysMv.set(systemMv(r->sys));
    out.charge = charge(r->status);
    out.chargeMa.set(chargeMa(r->charge));
    out.faults.set(r->faults);
    out.throttled = r->bat & 0x80;   // THERM_STAT
    out.tsPct.set(tsPct(r->ts));
    Battery b = battery(*r);
    bool present = b == Battery::Fitted || (b == Battery::Unsure && c.batterySeen);
    if (b == Battery::Missing) out.battery.set(false);
    else if (present) out.battery.set(true);
    if (present) {
        int mv = batteryMv(r->bat);
        out.batMv.set(mv);
        out.batPct.set(percent(mv));
        out.low = onBat && mv < kLowWarnMv;
    }
    if (!poe) {
        if (!onBat) out.source = hw::Source::Usb;
        else if (present) out.source = hw::Source::Battery;
    }
}

}  // namespace powerlogic
