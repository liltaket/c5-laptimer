// What the 17 LEDs and the buzzer show, as data: leds.cpp sends each frame to
// the LEDs and sets the buzzer's tone. One thing at a time, by priority:
//
//   LEDs:   lab > self-test walk > turning off > updating > race start/stop >
//           pass flash > error pattern > charge gauge > idle colour
//   The idle colour only on outside power: on the battery (or before the
//   power source is known) the ring stays dark when nothing happens.
//   buzzer: self-test tones > race start/stop > ready chime > pass beep
//
// Errors, worst first: low battery (red double blink), the timing radio
// failed (steady red), no network (slow amber blink): a cable is in but the
// timer has no address. No cable is no error: a gate on LoRa runs without.
// The charge gauge, on outside power with a battery: the ring lit up to the
// battery's percent. While it charges it breathes: lit most of the time,
// with a slow soft dip. Green charging, amber pre-charging (nearly empty),
// cyan held off because it is too cold and orange because it is too hot
// (the top segment blinks in both), white not charging, the whole ring green
// when full.
// The LED self-test walks the ring's segments in order, one a second: the
// first red, every fifth green, the rest white, the ones done dim.
// The lab (/ledlab) sets any colour per LED at any level, to find which LED
// is where and which levels are right, until kLabMs after its last change.
// Every change of light eases in and out, scaled by perceived brightness.
// At start the LEDs stay dark until fadeIn(), then all of it fades in.
// Power saving picks Lights: All, only the events (passes, race, turning
// off, and a short error blip every kBlipEveryMs), or Off.
// The beep setting silences everything but the self-test, which is asked
// for. Every LED level is scaled to at most kMaxLevel (current limit).
//
// No ESP-IDF here: test/test_signals.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace sig {

constexpr int kLeds = 17;
// LEDs 0-3 stay dark (only the lab lights them). 4-16 are a ring on the top,
// some in pairs side by side: each pair is one segment, so the ring is nine
// evenly spread segments, drawn in this order. A sweep round the ring moves
// at an even pace and lights a pair's two LEDs one after the other, each at
// its own place (kPairApart of a segment apart).
constexpr int kSegments = 9;
struct Segment {
    uint8_t first, count;
};
constexpr Segment kRing[kSegments] = {{4, 1}, {5, 1}, {6, 2}, {8, 2}, {10, 1}, {11, 1}, {12, 1}, {13, 2}, {15, 2}};
constexpr float kPairApart = 0.4f;
// Full brightness, as a level of 255, by where the 5 V comes from and the
// daylight (daylight.h): the day level in daylight, the night level in the
// dark, between them in twilight. Any frame is also scaled down to keep its
// estimated current within budgetMa (below).
// USB and the battery: 48, about 150 mA for the ring white.
constexpr int kMaxLevel = 48, kNightLevel = 12;
// PoE: full by day; the ring white would then be about 800 mA, so the
// budget holds white to about 700.
constexpr int kMaxLevelPoe = 255, kNightLevelPoe = 24;
// What stays lit (the idle colour, the charge gauge, a race running) is
// kStillPct of that, so passes, starts and errors stand out above it.
constexpr int kStillPct = 75;

// The LEDs' current, estimated from a frame: about 20 mA per WS2812B channel
// at 255, and about 1 mA for each LED dark.
constexpr int kChannelMa = 20, kIdleMa = 1;
// The LEDs' current limits. PoE: the 2 A buck less the charger's 1.3 A.
constexpr int kBudgetMa = 250, kBudgetMaPoe = 700;
constexpr uint32_t kLabMs = 10 * 60 * 1000;

struct Lab {
    uint8_t rgb[kLeds][3] = {};
    uint8_t level = 0;   // of 255, for every LED
};

struct Look {
    uint8_t brightness = 100;   // percent of maxLevel
    uint8_t maxLevel = kMaxLevel;   // daylight::maxLevel()
    uint16_t budgetMa = kBudgetMa;  // the current limit: kBudgetMa or kBudgetMaPoe
    uint8_t idle[3] = {0, 0, 255};
    const uint8_t (*pilot)[3] = nullptr;   // a colour per channel, RGB
    int pilots = 0;
    uint16_t flashMs = 400;
    bool beep = false;
};

enum class Lights : uint8_t { All, EventsOnly, Off };
enum class Charge : uint8_t { None, Charging, Pre, Cold, Hot, Paused, Full };   // None: no gauge

struct Status {
    bool lowBattery = false;
    bool radioFault = false;
    bool offline = false;
    bool baseLost = false;   // a base station polled this timer, and has stopped
    bool turningOff = false;
    bool updating = false;   // firmware update in progress (suppresses lost-link errors)
    bool battery = false;   // on the battery, or the source not known yet: no idle colour
    Charge charge = Charge::None;
    int8_t batPct = -1;   // -1: unknown, then the whole ring pulses
    Lights lights = Lights::All;
};

enum class Error : uint8_t { None, BaseLost, Offline, RadioFault, LowBattery };   // rising priority
Error topError(const Status& s);

struct Frame {
    uint8_t grb[3 * kLeds] = {};   // WS2812B order
    uint16_t toneHz = 0;           // 0: silent
    bool limited = false;          // scaled down to budgetMa
};
int estimateMa(const Frame& f);

class Player {
public:
    // Dark until fadeIn(); from then on everything fades in over kFadeInMs.
    void hold() { held_ = true; }
    void fadeIn(uint32_t nowMs);
    void ready(uint32_t nowMs);
    void pass(uint8_t slot, uint32_t nowMs);
    // The LapRF race state (0 stopped, 1 or 2 running) whenever a client
    // sets it. Any start plays the start sequence; only a change to
    // stopped plays the stop tone. While a race runs the idle colour
    // breathes, over the charge gauge.
    void raceState(uint8_t state, uint32_t nowMs);
    void selfTestBuzzer(uint32_t nowMs);
    void selfTestLeds(uint32_t nowMs);
    void lab(const Lab& l, uint32_t nowMs);
    void labOff() { lab_.on = false; }
    bool labOn(uint32_t nowMs) const { return lab_.active(nowMs, kLabMs); }
    // ms of the lab left, 0 when it is off.
    uint32_t labLeftMs(uint32_t nowMs) const { return labOn(nowMs) ? kLabMs - (nowMs - lab_.startMs) : 0; }

    // The frame for nowMs. Returns how long it stays valid, in ms.
    uint32_t render(uint32_t nowMs, const Look& look, const Status& status, Frame& out) const;

private:
    struct Shown {
        bool on = false;
        uint32_t startMs = 0;
        bool active(uint32_t nowMs, uint32_t lengthMs) const { return on && nowMs - startMs < lengthMs; }
        void start(uint32_t nowMs) { on = true, startMs = nowMs; }
    };
    Shown fadeIn_, ready_, pass_, start_, stop_, testTones_, testWalk_, lab_;
    Lab labLook_;
    uint8_t passSlot_ = 0;
    uint8_t race_ = 0;
    bool held_ = false;
};

constexpr uint32_t kFrameMs = 20;   // between frames while anything moves

// Eases every change between frames, a change of state too (a pass flash
// back to the idle colour, an error coming), so nothing snaps: each channel
// closes most of the gap within kSmoothMs.
constexpr uint32_t kSmoothMs = 120;
class Smoother {
public:
    // Turns f into the next step towards it; true while it is not there yet.
    bool apply(Frame& f, uint32_t nowMs);
    // Start the next change from all dark.
    void reset() {
        memset(last_, 0, sizeof last_);
        lastMs_ = 0;
    }

private:
    uint8_t last_[3 * kLeds] = {};
    uint32_t lastMs_ = 0;
};

// Lengths, for the tests and leds.cpp.
constexpr uint32_t kFadeInMs = 1500;
constexpr uint32_t kReadyMs = 300;
constexpr uint32_t kPassBeepMs = 120;
constexpr uint32_t kStartMs = 2000;
constexpr uint32_t kStopMs = 600;
constexpr uint32_t kTestTonesMs = 800;
constexpr uint32_t kTestStepMs = 1000;
constexpr uint32_t kTestWalkMs = kSegments * kTestStepMs;
constexpr uint32_t kBlipEveryMs = 5000, kBlipMs = 1000;
// Blinks ease in over kRiseMs and out over kFallMs; the low-battery blinks
// are kBlink2Ms each.
constexpr int32_t kRiseMs = 200, kFallMs = 350, kBlink2Ms = 180;
// Breathing: lit, then a dip to kBreathLow of the perceived brightness and
// back over the last kBreathDipMs of every kBreathMs.
constexpr uint32_t kBreathMs = 3200, kBreathDipMs = 1100;
constexpr float kBreathLow = 0.3f;
// Firmware update chase: one turn round the ring in cyan, suppressing
// lost-link/offline blinks.
constexpr uint32_t kUpdateSpinMs = 1400;
void drawUpdating(Frame& f, uint32_t nowMs, int level);

}  // namespace sig
