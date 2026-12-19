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

// The ADC and status registers, read together.
struct Registers {
    uint8_t status = 0;   // REG0B
    uint8_t faults = 0;   // REG0C
    uint8_t bat = 0;      // REG0E
    uint8_t sys = 0;      // REG0F
    uint8_t bus = 0;      // REG11
    uint8_t charge = 0;   // REG12
};

inline int batteryMv(uint8_t reg0e) { return 2304 + 20 * (reg0e & 0x7F); }
inline int systemMv(uint8_t reg0f) { return 2304 + 20 * (reg0f & 0x7F); }
inline int busMv(uint8_t reg11) { return 2600 + 100 * (reg11 & 0x7F); }
inline int chargeMa(uint8_t reg12) { return 50 * (reg12 & 0x7F); }
// All ADC results zero: no conversion has finished yet.
inline bool converted(const Registers& r) { return (r.bat & 0x7F) || (r.sys & 0x7F) || (r.bus & 0x7F); }
// VBUS_STAT: no input (0) or the charger boosting the battery out (7).
inline bool onBattery(uint8_t reg0b) {
    int s = reg0b >> 5;
    return s == 0 || s == 7;
}
hw::Charge charge(uint8_t reg0b);
// With no battery the BAT pin sits near the charge voltage at 0 mA, so on
// outside power a full battery and none look the same: both count as none.
bool batteryPresent(const Registers& r);
// Rough state of charge of one Li-ion cell at rest, 0-100.
int percent(int mv);

// r null: no charger reading. poeMv < 0: the PoE sense is not working.
void describe(const Registers* r, int poeMv, hw::Power& out);

// The cut-off: true once kCutoffReadings readings in a row were under
// kCutoffMv while running from the battery.
class LowBatteryGuard {
public:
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
