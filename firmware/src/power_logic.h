// The BQ25895 charger's registers and the PoE sense, as data: voltages,
// charge state, power source, a battery estimate, and the low-battery
// cut-off. The cells have no protection board, so the cut-off is the only
// thing that stops them being run flat.
//
// No ESP-IDF here: test/test_power.cpp.
#pragma once

#include <stdint.h>

#include "hw_json.h"

namespace powerlogic {

constexpr int kPoePresentMv = 30000;
constexpr int kNoBatteryMv = 2500;   // readings under this: no battery fitted
constexpr int kCutoffMv = 3300;      // kCutoffReadings in a row below this on battery: ship mode
constexpr int kCutoffReadings = 10;
constexpr int kLowWarnMv = 3500;     // on battery below this: the low-battery warning

// The charge settings one may choose (hw::PowerSettings). Never more current
// than the board has always charged with: the cells have no protection
// board, and their size is not known here. A lower full voltage charges the
// cells less far and makes them last longer.
constexpr int kMinChargeMa = 256, kMaxChargeMa = 1024;   // REG04 steps of 64 mA
constexpr int kMinFullMv = 4000, kMaxFullMv = 4208;      // REG06 steps of 16 mV from 3840
static_assert(kMaxChargeMa == hw::PowerSettings().maxMa && kMaxFullMv == hw::PowerSettings().fullMv,
              "the defaults are the limits");
bool valid(const hw::PowerSettings& s);
constexpr char kSettingsRange[] = "max_ma must be 256-1024, full_mv 4000-4208";
static_assert(kMinChargeMa == 256 && kMaxChargeMa == 1024 && kMinFullMv == 4000 && kMaxFullMv == 4208,
              "kSettingsRange says the limits");
// The settings rounded down to the charger's steps; valid() still applies.
hw::PowerSettings stepped(const hw::PowerSettings& s);
inline uint8_t chargeCode(const hw::PowerSettings& s) { return (uint8_t)(s.charge ? s.maxMa / 64 : 0); }   // REG04[6:0]
inline uint8_t fullCode(const hw::PowerSettings& s) { return (uint8_t)(((s.fullMv - 3840) / 16) << 2); }    // REG06[7:2]

// Charging stops while the timer's own temperature is under kColdStopC and
// starts again over kColdResumeC. Lithium cells must not be charged below
// 0 C, and the board's TS pin reads a fixed level (no thermistor at the
// cells, as far as measured). The chip runs 25-30 C above the room
// (measured indoors, scanning and charging), so these mean about 0 C
// around the timer. A rough guard: a thermistor at the cells would be
// better.
constexpr float kColdStopC = 25.0f, kColdResumeC = 28.0f;
// Likewise it stops over kHotStopC and starts again under kHotResumeC: cells
// must not be charged above about 45 C, which is about 70 C on the chip.
// Indoors, charging at 1 A, the chip read up to 58 C.
constexpr float kHotStopC = 70.0f, kHotResumeC = 65.0f;
// A battery is surely fitted when it takes at least this much charge
// current, or reads under kSurelyFittedMv (an empty input sits at the
// charge voltage, at least kMinFullMv).
constexpr int kFittedChargeMa = 100;
constexpr int kSurelyFittedMv = 3900;

// The ADC and status registers, read together.
struct Registers {
    uint8_t status = 0;   // REG0B
    uint8_t faults = 0;   // REG0C
    uint8_t bat = 0;      // REG0E
    uint8_t sys = 0;      // REG0F
    uint8_t ts = 0;       // REG10
    uint8_t bus = 0;      // REG11
    uint8_t charge = 0;   // REG12
};

inline int batteryMv(uint8_t reg0e) { return 2304 + 20 * (reg0e & 0x7F); }
inline int systemMv(uint8_t reg0f) { return 2304 + 20 * (reg0f & 0x7F); }
inline int busMv(uint8_t reg11) { return 2600 + 100 * (reg11 & 0x7F); }
inline int chargeMa(uint8_t reg12) { return 50 * (reg12 & 0x7F); }
inline float tsPct(uint8_t reg10) { return 21.0f + 0.465f * (reg10 & 0x7F); }
// All ADC results zero: no conversion has finished yet.
inline bool converted(const Registers& r) { return (r.bat & 0x7F) || (r.sys & 0x7F) || (r.bus & 0x7F); }
// VBUS_STAT: no input (0) or the charger boosting the battery out (7).
inline bool onBattery(uint8_t reg0b) {
    int s = reg0b >> 5;
    return s == 0 || s == 7;
}
hw::Charge charge(uint8_t reg0b);
// With no battery the BAT pin sits near the charge voltage at 0 mA, so on
// outside power a full battery and none look the same: Unsure. The caller
// remembers whether it has seen one (Fitted) since.
enum class Battery : uint8_t { Unsure, Missing, Fitted };
Battery battery(const Registers& r);
// The charge left (bat_pct), 0-100, from the cells' voltage at rest: a
// typical Li-ion curve, not a straight line (flat in the middle, steep at
// both ends), with 0 at kCutoffMv. Not measured on these cells.
int percent(int restMv);

// A reading is not the voltage at rest: the cells read higher while they
// charge and lower under load. kCellMohm takes the current back out: the
// cells' resistance and polarisation, the wiring and the charger's FET
// together, estimated for two 18350 cells in parallel.
constexpr int kCellMohm = 100;
// On battery the charger does not measure the current out. The timer's own
// draw besides the LEDs is an estimate; the LEDs' comes from what they
// show (signals.h estimateMa, on 5 V through the charger's boost).
constexpr int kBaseLoadMa = 120;
constexpr int kBoostEfficiencyPct = 90;
inline int ledBatteryMa(int ledMa, int batMv) {
    return batMv > 0 ? ledMa * 5000 * 100 / (batMv * kBoostEfficiencyPct) : 0;
}
inline int restMv(int mv, int chargeMa, int loadMa) { return mv - (chargeMa - loadMa) * kCellMohm / 1000; }
// Charging at constant voltage (a reading within kCvBandMv of the full
// voltage) the voltage says little: the current falls from the set maximum
// to the charger's termination current (REG05, 256 mA from reset) while
// the cells fill the last kCvSpanPct below the full voltage's percent.
constexpr int kCvBandMv = 40;
constexpr int kTermMa = 256;
constexpr int kCvSpanPct = 12;

// bat_pct as shown: the voltage at rest smoothed over about 20 s of
// readings, and held so it only falls on battery and only rises while
// charging, unless it moves kJumpPct the other way (a battery changed, or
// a wrong first guess). Otherwise it follows at kHoldPct.
class BatteryGauge {
public:
    static constexpr float kSmoothing = 0.1f;   // per reading, every 2 s
    static constexpr int kJumpPct = 5, kHoldPct = 2;
    static constexpr float kSettledMv = 3;   // smoothed within this of the reading: settled
    // One reading: loadMa is the draw on battery (ignored on outside
    // power). Returns the percent to show, -1 with no battery reading.
    int sample(int mv, hw::Charge charge, int chargeMa, int loadMa, const hw::PowerSettings& s, bool onBattery);
    int shown() const { return shown_; }

private:
    float restMv_ = 0;
    bool have_ = false;
    int shown_ = -1;
    int catching_ = 0;   // following a jump: +1 up, -1 down
};

// What the charger's registers do not hold.
struct Context {
    hw::PowerSettings settings;
    bool turningOff = false;
    bool batterySeen = false;   // Fitted in a reading since, and none Missing
    hw::Opt<float> tempC;
    bool cold = false, hot = false;
    hw::Opt<int> batPct;   // BatteryGauge's; else from the reading alone
};
// r null: no charger reading. poeMv < 0: the PoE sense is not working.
void describe(const Registers* r, int poeMv, const Context& c, hw::Power& out);

// The timer runs from its cells: the charger says so, and no PoE is seen.
inline bool batteryOnly(const hw::Power& p) {
    return p.source == hw::Source::Battery && !(p.poeMv.known && p.poeMv.value >= kPoePresentMv);
}

// Holds charging off while the timer is too cold or too hot. An unknown
// temperature leaves it as it was.
class TempGuard {
public:
    void sample(const hw::Opt<float>& tempC) {
        if (!tempC.known) return;
        cold_ = cold_ ? tempC.value < kColdResumeC : tempC.value < kColdStopC;
        hot_ = hot_ ? tempC.value > kHotResumeC : tempC.value > kHotStopC;
    }
    bool cold() const { return cold_; }
    bool hot() const { return hot_; }

private:
    bool cold_ = false, hot_ = false;
};

// The cut-off: true once kCutoffReadings readings in a row were under
// kCutoffMv while running from the battery. A restart is no reading: the
// caller keeps count() over restarts and gives it back, so a timer that
// keeps restarting on a flat battery is still cut off.
class LowBatteryGuard {
public:
    explicit LowBatteryGuard(int count = 0) : count_(count < 0 ? 0 : count > kCutoffReadings ? kCutoffReadings : count) {}
    int count() const { return count_; }
    bool sample(bool onBattery, int mv) {
        if (!onBattery || mv >= kCutoffMv || mv < kNoBatteryMv) {
            count_ = 0;
            return false;
        }
        if (count_ < kCutoffReadings) ++count_;
        return count_ >= kCutoffReadings;
    }

private:
    int count_ = 0;
};

}  // namespace powerlogic
