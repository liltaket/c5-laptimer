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
// Rough state of charge of one Li-ion cell at rest, 0-100.
int percent(int mv);

// What the charger's registers do not hold.
struct Context {
    hw::PowerSettings settings;
    bool turningOff = false;
    bool batterySeen = false;   // Fitted in a reading since, and none Missing
    hw::Opt<float> tempC;
    bool cold = false, hot = false;
};
// r null: no charger reading. poeMv < 0: the PoE sense is not working.
void describe(const Registers* r, int poeMv, const Context& c, hw::Power& out);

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
