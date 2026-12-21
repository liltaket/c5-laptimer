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
    // Voltage at rest of a typical Li-ion (NMC) cell against its charge,
    // with the charge below kCutoffMv (a few %) left out.
    static const struct {
        int mv, pct;
    } kCurve[] = {{kCutoffMv, 0}, {3450, 4},  {3550, 9},  {3650, 19}, {3710, 29}, {3760, 39}, {3810, 49},
                  {3870, 59},     {3940, 69}, {4010, 79}, {4090, 89}, {4180, 99}, {4200, 100}};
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

int BatteryGauge::sample(int mv, hw::Charge charge, int chargeMa, int loadMa, const hw::PowerSettings& s,
                         bool onBattery) {
    if (mv < kNoBatteryMv) {
        *this = BatteryGauge();
        return -1;
    }
    const bool charging = charge == hw::Charge::Pre || charge == hw::Charge::Fast;
    const float rest = (float)restMv(mv, charging ? chargeMa : 0, onBattery ? loadMa : 0);
    restMv_ = have_ ? restMv_ + (rest - restMv_) * kSmoothing : rest;
    have_ = true;
    if (charge == hw::Charge::Done) restMv_ = (float)s.fullMv;   // as full as it is set to charge
    int raw = percent((int)(restMv_ + 0.5f));
    if (charge == hw::Charge::Fast && mv >= s.fullMv - kCvBandMv && s.maxMa > kTermMa) {
        const int span = s.maxMa - kTermMa;
        const int left = chargeMa < kTermMa ? 0 : chargeMa - kTermMa > span ? span : chargeMa - kTermMa;
        const int top = percent(s.fullMv);   // the level once the charger says done
        raw = top - kCvSpanPct + kCvSpanPct * (span - left) / span;
        if (raw > top - 1) raw = top - 1;
    }
    // The way it may move now; a jump the other way is followed until the
    // smoothed level has settled on the readings.
    int way = onBattery ? -1 : charging ? 1 : 0;
    if (shown_ < 0 || charge == hw::Charge::Done) {
        shown_ = raw;
        catching_ = 0;
        return shown_;
    }
    if (way && (raw - shown_) * way <= -kJumpPct) catching_ = -way;
    const float behind = rest - restMv_;
    if (catching_ && (behind < kSettledMv && behind > -kSettledMv)) catching_ = 0;   // caught up
    if (catching_ || (way ? (raw - shown_) * way > 0 : raw >= shown_ + kHoldPct || raw <= shown_ - kHoldPct))
        shown_ = raw;
    return shown_;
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
        out.batPct.set(c.batPct.known ? c.batPct.value : percent(mv));
        out.low = onBat && mv < kLowWarnMv;
    }
    if (!poe) {
        if (!onBat) out.source = hw::Source::Usb;
        else if (present) out.source = hw::Source::Battery;
    }
}

}  // namespace powerlogic
