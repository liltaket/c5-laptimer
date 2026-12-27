// What the LEDs and the buzzer show, as data: leds.cpp sends each frame to
// the LEDs and sets the buzzer's tone.
//
// One scene owns the ring at a time: the first in kScenes (below, the one
// list of what goes over what) that holds. Short events lie over it and give
// it back: a race's start (green), its end (a white swell) and each pass (the
// channel's colour). When a scene ends, whatever holds then takes over.
//
// Red is the race's: steady for get ready, a broken ring when laps are not
// counted. Green is go, and a battery that charges or is full.
//
// Nothing snaps. A change of scene is a blend from what was shown, an event
// fades in over the scene and out again, and brightness, daylight and the
// idle colour's level glide. A start is the exception in speed: red turns
// green in kGoMs, half of it before the start and half after. A start without
// that red (LiveTime's) is green at once, dips and comes back, to show on a
// ring that is green already.
//
// Colours are kept in 16 bits per channel as the square root of the light,
// close to how bright it looks, so a fade moves evenly to the eye. A blend of
// two colours keeps the brightness between theirs all the way: no dark or
// grey middle. The LEDs take 8 bits, coarse when dim, so in a change each LED
// rounds at a point of its own and the ring as a whole moves in finer steps.
// What stands still is whole steps, the same on every LED. (Dithering over
// time would flicker: the LED task runs about every 10 ms while the timer
// scans, so 50 Hz at best, and unevenly.)
//
// While a timer of somebody else is near, each shows its owner's colour, still
// and all round, in place of the gauge and the idle colour. Alone it never does.
// The charge scenes are a gauge: the ring lit up to the battery's percent.
// For kFlyingMs after a pass they, the idle colour and the owner's step back to
// a low glow, as in a race, so that the next pass stands out.
// The LED self-test walks the ring's segments in order, one a second: the
// first red, every fifth green, the rest white, the ones done dim.
// Pairing with a base station shows a row of four colours for the user to
// compare with the page: one colour at a time on the whole ring, dark between
// them so that the same colour twice is seen as two, with a beep for each and
// a long one for the first. The row is asked for, so it shows and sounds
// whatever the brightness and beep settings, and it starts from the dark, so
// that no colour mixes with what was shown before.
// The lab (/ledlab) sets any colour per LED at any level, to find which LED
// is where and which levels are right, until kLabMs after its last change.
// At start the LEDs stay dark until fadeIn(), then all of it fades in.
// Power saving picks Lights: All, only the events, faults and warnings, or
// Off.
// The beep setting silences everything but the self-test and the pairing row,
// which are asked for. Any frame is held within the current limit.
//
// Whole numbers only (the ESP32-C5 has no floating point unit).
// No ESP-IDF here: test/test_signals.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace sig {

constexpr int kLeds = 17;
// LEDs 0-3 stay dark (only the lab lights them). 4-16 are a ring on the top,
// some in pairs side by side: each pair is one segment, so the ring is nine
// evenly spread segments, drawn in this order. A light that moves round the
// ring does so at an even pace and lights a pair's two LEDs one after the
// other, each at its own place (kPairApart hundredths of a segment apart).
constexpr int kSegments = 9;
struct Segment {
    uint8_t first, count;
};
constexpr Segment kRing[kSegments] = {{4, 1}, {5, 1}, {6, 2}, {8, 2}, {10, 1}, {11, 1}, {12, 1}, {13, 2}, {15, 2}};
constexpr int kRingLeds = 13;
constexpr int kPairApart = 40;
// Full brightness, as a level of 255, by where the 5 V comes from and the
// daylight (daylight.h): the day level in daylight, the night level in the
// dark, between them in twilight. Any frame is also scaled down to keep its
// estimated current within budgetMa (below).
// USB and the battery: 48, about 150 mA for the ring white.
constexpr int kMaxLevel = 48, kNightLevel = 12;
// PoE: full by day; the ring white would then be about 800 mA, so the
// budget holds white to about 700.
constexpr int kMaxLevelPoe = 255, kNightLevelPoe = 24;
// What stays lit (the idle colour, the charge gauge, a staged round) is
// kStillPct of that, so passes, starts and errors stand out above it; while
// quads fly (a race, or a pass in the last kFlyingMs) it is kGlowPct.
constexpr int kStillPct = 75, kGlowPct = 20;
constexpr uint32_t kFlyingMs = 60000;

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
    uint8_t rowLevel = kMaxLevelPoe;   // the pairing row's: the PoE pair on USB too, within budgetMa
    uint16_t budgetMa = kBudgetMa;  // the current limit: kBudgetMa or kBudgetMaPoe
    uint8_t idle[3] = {0, 0, 255};
    const uint8_t (*pilot)[3] = nullptr;   // a colour per channel, RGB
    int pilots = 0;
    uint16_t flashMs = 400;   // a pass, from its first light until it starts to fade
    bool beep = false;
};

enum class Lights : uint8_t { All, EventsOnly, Off };
// Held: too cold or too hot, the charger goes on by itself. None: no gauge.
enum class Charge : uint8_t { None, Charging, Held, Paused, Full };

// Being paired. Open: the user has asked for it on the timer's page, and a
// base station may be added for a while. Not merely that the timer has none:
// many never will. Row: the four colours to compare. Tried: a row ended and no
// pair came of it.
enum class Pairing : uint8_t { None, Open, Row, Tried };
enum class RowColour : uint8_t { Red, Yellow, Blue, White };
constexpr int kRowColours = 4;

// The owners' colours, the same on the page. None: no timer of somebody else is
// near. No green, amber or red: those say something else. A pass can have a
// colour close to one of them, but it flashes and these stand still. To be
// given out in this order: the first few are the furthest apart.
enum class Owner : uint8_t { None, Blue, Lime, Pink, SkyBlue, Coral, Purple };
constexpr int kOwners = 6;
extern const uint8_t kOwnerRgb[kOwners][3];   // from Blue

struct Status {
    bool lowBattery = false;
    bool radioFault = false;
    bool offline = false;
    bool baseLost = false;   // BaseWatch::lost()
    bool turningOff = false;
    bool updating = false;
    bool battery = false;   // on the battery, or the source not known yet: no idle colour
    Charge charge = Charge::None;
    int8_t batPct = -1;   // -1: unknown, then the whole ring
    Lights lights = Lights::All;
    Owner whose = Owner::None;
    Pairing pairing = Pairing::None;
    RowColour row[kRowColours] = {};   // with Pairing::Row; another row starts from its first colour
};

// What goes over what, the first first. fadeMs: the blend into the scene.
// events: the start, the end and passes show over it. EventsOnly: whether
// power saving's EventsOnly still shows it, as one blink every kBlipEveryMs.
enum class Scene : uint8_t {
    Lab,          // the lab's own colours
    SelfTest,     // the walk round the ring
    LightsOff,    // dark at once: the 5 V rail may be cut
    TurningOff,   // everything fades out for good
    Updating,     // a cyan light travels round a cyan glow
    PairRow,      // the pairing row, one colour at a time, with beeps
    RadioFault,   // every other segment red, a slow pulse: the receiver has failed, laps are not counted
    Staged,       // steady red: get ready
    Race,         // the idle colour or the owner's, low, breathing
    LowBattery,   // the gauge's first segment alone, amber, a slow pulse
    Offline,      // an amber swell now and then over the scene below: a cable, but no address
    PairOpen,     // the same in white: asked to pair, and waits for a base station
    PairTried,    // every other segment violet, a slow pulse: tried to pair, and not finished
    Whose,        // the owner's colour: a timer of somebody else is near
    Charging,     // the gauge green, breathing
    Held,         // the gauge white, its top segment breathing
    Paused,       // the gauge white
    Full,         // the ring green
    BaseLost,     // a few violet swells over the scene below. Never over the gauge: a timer that charges is calm
    Idle,         // the idle colour
    Dark,         // nothing to show
};
struct SceneInfo {
    Scene scene;
    const char* name;
    uint16_t fadeMs;
    bool events, whenEventsOnly;
};
constexpr SceneInfo kScenes[] = {
    {Scene::Lab, "lab", 0, false, true},
    {Scene::SelfTest, "self-test", 200, false, true},
    {Scene::LightsOff, "lights off", 0, false, true},
    {Scene::TurningOff, "turning off", 2500, false, true},
    {Scene::Updating, "updating", 700, false, true},
    {Scene::PairRow, "pairing row", 400, false, true},
    {Scene::RadioFault, "receiver failed", 500, true, true},
    {Scene::Staged, "round staged", 600, true, false},
    {Scene::Race, "race runs", 900, true, false},
    {Scene::LowBattery, "low battery", 500, true, true},
    {Scene::Offline, "no network", 700, true, true},
    {Scene::PairOpen, "waits to be paired", 700, true, false},
    {Scene::PairTried, "not paired", 500, true, true},
    {Scene::Whose, "whose it is", 900, true, false},
    {Scene::Charging, "charging", 900, true, false},
    {Scene::Held, "charging held", 900, true, false},
    {Scene::Paused, "not charging", 900, true, false},
    {Scene::Full, "full", 900, true, false},
    {Scene::BaseLost, "base station lost", 700, true, false},
    {Scene::Idle, "idle", 900, true, false},
    {Scene::Dark, "dark", 900, true, true},
};
constexpr int kSceneCount = sizeof kScenes / sizeof kScenes[0];
constexpr const SceneInfo& info(Scene s) { return kScenes[(int)s]; }
constexpr bool inOrder() {
    for (int i = 0; i < kSceneCount; ++i)
        if ((int)kScenes[i].scene != i) return false;
    return kSceneCount == (int)Scene::Dark + 1;
}
static_assert(inOrder(), "kScenes lists every Scene in the order of the enum");

// Whether to say that the base station went away: for kBaseWordMs, and only of
// one that had stayed. Nobody has to do anything about it, and the page says
// it for as long as it is so.
class BaseWatch {
public:
    // Often. polls: how many this timer has answered since boot.
    bool lost(uint32_t nowMs, uint32_t polls);

private:
    uint32_t polls_ = 0, cameMs_ = 0, heardMs_ = 0, wordMs_ = 0;
    bool here_ = false, word_ = false;
};

struct Frame {
    uint8_t grb[3 * kLeds] = {};   // WS2812B order
    uint16_t toneHz = 0;           // 0: silent
    bool limited = false;          // scaled down to budgetMa
};
int estimateMa(const Frame& f);

// A colour: the square root of each channel's light, 65535 full on.
struct Px {
    uint16_t c[3];   // RGB
};
struct Ring {
    Px led[kLeds];
};
Px px(const uint8_t rgb[3], uint32_t amount = 65535);   // amount: of the perceived brightness
Px mix(const Px& a, const Px& b, uint32_t x);           // x 0: a, 65535: b

// A light laid over the scene: in over riseMs, held, out over fallMs.
class Layer {
public:
    void start(uint32_t atMs, const Px& p, uint32_t riseMs, uint32_t holdMs, uint32_t fallMs);
    void cancel(uint32_t nowMs, uint32_t fallMs);   // out from where it is
    // How much of it shows (0-65535) and its colour; both flow on from what
    // showed before a start() over a light still on.
    uint32_t alpha(uint32_t nowMs) const;
    Px colour(uint32_t nowMs) const;
    bool on(uint32_t nowMs) const { return on_ && (int32_t)(nowMs - endMs()) < 0; }
    bool started(uint32_t nowMs) const { return (int32_t)(nowMs - startMs_) >= 0; }
    uint32_t startMs() const { return startMs_; }
    void clear() { on_ = false; }

private:
    uint32_t endMs() const { return startMs_ + riseMs_ + holdMs_ + fallMs_; }
    Px px_ = {}, fromPx_ = {};
    uint32_t startMs_ = 0;
    uint16_t riseMs_ = 0, holdMs_ = 0, fallMs_ = 0, from_ = 0, peak_ = 0;
    bool on_ = false;
};

class Player {
public:
    // Dark until fadeIn(); from then on everything fades in over kFadeInMs.
    void hold() { held_ = true, leaving_ = false; }
    void fadeIn(uint32_t nowMs);
    // Everything fades to dark and stays so: the timer restarts.
    void fadeOut(uint32_t nowMs);
    void ready(uint32_t nowMs) { ready_.start(nowMs); }
    // Shown for look.flashMs. Passes close together each get at least
    // kPassMinMs, in turn, each colour flowing into the next.
    void pass(uint8_t slot, uint32_t nowMs);
    // The timer's own round will start at startMs, or was called off.
    void raceStaged(uint32_t startMs);
    void raceCalledOff(uint32_t nowMs);
    // The race state (0 stopped, 1 or 2 running) whenever it is set. The
    // staged round's start is shown at its time already; any other start is
    // shown at once. Only a change to stopped shows an end.
    void raceState(uint8_t state, uint32_t nowMs);
    void selfTestBuzzer(uint32_t nowMs) { testTones_.start(nowMs); }
    void selfTestLeds(uint32_t nowMs) { testWalk_.start(nowMs); }
    void lab(const Lab& l, uint32_t nowMs);
    void labOff() { lab_.on = false; }
    bool labOn(uint32_t nowMs) const { return lab_.active(nowMs, kLabMs); }
    // ms of the lab left, 0 when it is off.
    uint32_t labLeftMs(uint32_t nowMs) const { return labOn(nowMs) ? kLabMs - (nowMs - lab_.startMs) : 0; }

    // The scene that owns the ring at nowMs.
    Scene owner(uint32_t nowMs, const Status& status) const;
    // The frame for nowMs, later than the last one's. Returns how long it
    // stays valid, in ms.
    uint32_t render(uint32_t nowMs, const Look& look, const Status& status, Frame& out);

private:
    struct Shown {
        bool on = false;
        uint32_t startMs = 0;
        bool active(uint32_t nowMs, uint32_t lengthMs) const { return on && nowMs - startMs < lengthMs; }
        void start(uint32_t nowMs) { on = true, startMs = nowMs; }
        void forget(uint32_t nowMs, uint32_t lengthMs) {   // startMs may be a little ahead
            if ((int32_t)(nowMs - startMs) >= (int32_t)lengthMs) on = false;
        }
    };
    // What a scene looks like, but for its movement: a change is a blend.
    struct Key {
        Scene scene = Scene::Dark, below = Scene::Dark;
        uint8_t lit = 0;   // segments
        uint8_t idle[3] = {};   // or the owner's
        uint32_t rowMs = 0;   // when the pairing row began
        bool operator==(const Key& o) const;
    };
    struct Draw;
    bool holds(Scene s, uint32_t nowMs, const Status& status) const;
    Scene next(Scene after, uint32_t nowMs, const Status& status) const;
    void forgetEnded(uint32_t nowMs);
    void nextPass(uint32_t atMs, const Look& look);
    void drawScene(Draw& d, Scene s, uint32_t sinceMs) const;
    void events(Ring& r, uint32_t nowMs, uint32_t amount) const;
    uint32_t master(uint32_t nowMs) const;

    Shown ready_, testTones_, testWalk_, lab_, start_, stop_, beep_;
    Layer go_, end_, pass_;
    Lab labLook_;
    uint8_t queue_[8] = {}, queued_ = 0;   // slots of the passes not shown yet
    uint8_t race_ = 0;
    bool goDips_ = false;   // a start without get ready before it
    bool staged_ = false, held_ = false, leaving_ = false, flying_ = false, begun_ = false;
    uint32_t stagedMs_ = 0, flyingMs_ = 0, fadeMs_ = 0, lastMs_ = 0, sceneMs_ = 0, blendMs_ = 0;
    bool fading_ = false, blending_ = false;
    bool raised_ = false;   // base_ and from_ are at the pairing row's level, not level_
    bool rowOn_ = false;
    RowColour row_[kRowColours] = {};   // the row shown
    uint32_t rowMs_ = 0;
    Key key_;
    Ring from_ = {}, base_ = {};   // the blend's start; the scene as last shown
    uint32_t level_ = 0, glow_ = 0, whole_ = 0;   // gliding, 0-65535 (render)
};

// Between frames while anything moves. The scan lets the LED task run about
// every 10 ms (c5lt.h): a little less, so it is ready each time.
constexpr uint32_t kFrameMs = 8;

// How long the LED task may wait when it last sent sentAgoMs ago and sends
// again every everyMs: not past that time. A wait of just everyMs can end a
// moment early, and without this the next look would be a whole wait later.
constexpr uint32_t waitUntilDue(uint32_t waitMs, uint32_t sentAgoMs, uint32_t everyMs) {
    return sentAgoMs < everyMs && everyMs - sentAgoMs < waitMs ? everyMs - sentAgoMs : waitMs;
}

// The updating scene alone, for update mode, where only this runs.
void drawUpdating(Frame& f, uint32_t phaseMs, int level);

// Lengths, for the tests and leds.cpp.
constexpr uint32_t kFadeInMs = 1500, kFadeOutMs = 600;
constexpr uint32_t kReadyMs = 300;
constexpr uint32_t kPassBeepMs = 120;
constexpr uint32_t kPassRiseMs = 60, kPassFlowMs = 100, kPassFallMs = 450, kPassMinMs = 200;   // flow: from another pass's colour
constexpr uint32_t kGoMs = 80, kGoHoldMs = 1100, kGoFallMs = 900;
constexpr uint32_t kGoDipAtMs = 250, kGoDipMs = 500;
constexpr uint32_t kEndRiseMs = 160, kEndHoldMs = 240, kEndFallMs = 900;
constexpr uint32_t kStartToneMs = 500, kStopToneMs = 400;
constexpr uint32_t kTestTonesMs = 800;
constexpr uint32_t kTestStepMs = 1000;
constexpr uint32_t kTestWalkMs = kSegments * kTestStepMs;
constexpr uint32_t kBlipEveryMs = 5000;
// Breathing: lit, then a dip and back over the last kBreathDipMs of every
// kBreathMs.
constexpr uint32_t kBreathMs = 4400, kBreathDipMs = 2000;
constexpr uint32_t kPulseMs = 1800;   // the receiver failed, not paired, low battery
constexpr uint32_t kSwellEveryMs = 4000, kSwellMs = 1600;   // no network, base station lost, waits to be paired
// A base station polls every 2 s while idle (lora.cpp), faster in a race:
// silent this long, it is gone. Here for less than kBaseStayMs, it only looked
// in, as one that is in use with another timer does. The word is three swells.
constexpr uint32_t kBaseGoneMs = 10000, kBaseStayMs = 60000, kBaseWordMs = 3 * kSwellEveryMs;
constexpr uint32_t kUpdateTurnMs = 2600;
// The pairing row: dark for kRowLeadMs, then each colour and its gap, and a
// longer gap before the row comes again: 5 s a turn.
constexpr uint32_t kRowLeadMs = 500, kRowLitMs = 750, kRowGapMs = 250, kRowPauseMs = 1250, kRowEdgeMs = 80;
constexpr uint32_t kRowStepMs = kRowLitMs + kRowGapMs;
constexpr uint32_t kRowTurnMs = kRowColours * kRowStepMs - kRowGapMs + kRowPauseMs;
constexpr uint32_t kRowFirstBeepMs = 250, kRowBeepMs = 80;

}  // namespace sig
