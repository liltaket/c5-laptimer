// What the 17 LEDs and the buzzer show, as data: leds.cpp sends each frame to
// the LEDs and sets the buzzer's tone. One thing at a time, by priority:
//
//   LEDs:   self-test chase > turning off > race start/stop > pass flash >
//           boot sweep > error pattern > charge gauge > idle colour
//   buzzer: self-test tones > race start/stop > ready chime > pass beep
//
// Errors, worst first: low battery (red double blink), the timing radio
// failed (steady red), no network (slow amber blink).
// The charge gauge, on outside power with a battery: the ring lit by the
// battery's percent, its top LED pulsing while it charges. Green charging,
// amber pre-charging (nearly empty), cyan held off because it is too cold,
// white not charging, the whole ring green when full.
// Power saving picks Lights: All, only the events (passes, race, turning
// off, and a short error blip every kBlipEveryMs), or Off.
// The beep setting silences everything but the self-test, which is asked
// for. Every LED level is scaled to at most kMaxLevel (current limit).
//
// No ESP-IDF here: test/test_signals.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace sig {

constexpr int kLeds = 17;
// Full brightness = this level of 255: about 200 mA for all LEDs white,
// safe on USB too (the board test firmware's limit).
constexpr int kMaxLevel = 48;

struct Look {
    uint8_t brightness = 60;   // percent of kMaxLevel
    uint8_t idle[3] = {0, 0, 255};
    const uint8_t (*pilot)[3] = nullptr;   // pilots colours, RGB
    int pilots = 0;
    uint16_t flashMs = 400;
    bool beep = false;
};

enum class Lights : uint8_t { All, EventsOnly, Off };
enum class Charge : uint8_t { None, Charging, Pre, Cold, Paused, Full };   // None: no gauge

struct Status {
    bool lowBattery = false;
    bool radioFault = false;
    bool offline = false;
    bool turningOff = false;
    Charge charge = Charge::None;
    int8_t batPct = -1;   // -1: unknown, then the whole ring pulses
    Lights lights = Lights::All;
};

enum class Error : uint8_t { None, Offline, RadioFault, LowBattery };   // rising priority
Error topError(const Status& s);

struct Frame {
    uint8_t grb[3 * kLeds] = {};   // WS2812B order
    uint16_t toneHz = 0;           // 0: silent
};

class Player {
public:
    void boot(uint32_t nowMs);
    void ready(uint32_t nowMs);
    void pass(uint8_t slot, uint32_t nowMs);
    // The LapRF race state (0 stopped, 1 or 2 running) whenever a client
    // sets it. Any start plays the start sequence; only a change to
    // stopped plays the stop tone.
    void raceState(uint8_t state, uint32_t nowMs);
    void selfTestBuzzer(uint32_t nowMs);
    void selfTestLeds(uint32_t nowMs);

    // The frame for nowMs. Returns how long it stays valid, in ms.
    uint32_t render(uint32_t nowMs, const Look& look, const Status& status, Frame& out) const;

private:
    struct Shown {
        bool on = false;
        uint32_t startMs = 0;
        bool active(uint32_t nowMs, uint32_t lengthMs) const { return on && nowMs - startMs < lengthMs; }
        void start(uint32_t nowMs) { on = true, startMs = nowMs; }
    };
    Shown boot_, ready_, pass_, start_, stop_, testTones_, testChase_;
    uint8_t passSlot_ = 0;
    uint8_t race_ = 0;
};

// Lengths, for the tests and leds.cpp.
constexpr uint32_t kBootMs = 17 * 40;
constexpr uint32_t kReadyMs = 300;
constexpr uint32_t kPassBeepMs = 120;
constexpr uint32_t kStartMs = 2000;
constexpr uint32_t kStopMs = 600;
constexpr uint32_t kTestTonesMs = 800;
constexpr uint32_t kTestChaseMs = 2 * kLeds * 50;
constexpr uint32_t kBlipEveryMs = 5000, kBlipMs = 1000;
constexpr uint32_t kPulseMs = 1500;   // the gauge's top LED, and an unknown percent

}  // namespace sig
