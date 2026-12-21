#include "signals.h"

#include <math.h>
#include <string.h>

namespace sig {
namespace {

constexpr uint16_t kLow = 2000, kMid = 2700, kHigh = 3400;   // the buzzer is loudest near 2.7 kHz
constexpr uint32_t kFast = 20;     // ms between frames while something moves
constexpr uint32_t kIdle = 500;

struct Step {
    uint32_t atMs, ms;
    uint16_t hz;
};

const Step kTestTones[] = {{0, 200, kLow}, {300, 200, kMid}, {600, 200, kHigh}};
// Three short beeps, then a long high one as the lights turn green.
const Step kStartTones[] = {{0, 150, kMid}, {500, 150, kMid}, {1000, 150, kMid}, {1500, 500, kHigh}};
const Step kStopTones[] = {{0, 400, kLow}};
const Step kReadyTones[] = {{0, 100, kMid}, {150, 150, kHigh}};
const Step kPassTones[] = {{0, kPassBeepMs, kMid}};

template <size_t N>
uint16_t toneAt(const Step (&steps)[N], uint32_t t) {
    for (const Step& s : steps)
        if (t >= s.atMs && t < s.atMs + s.ms) return s.hz;
    return 0;
}

void put(Frame& f, int i, const uint8_t rgb[3], int level) {
    f.grb[3 * i] = (uint8_t)(rgb[1] * level / 255);
    f.grb[3 * i + 1] = (uint8_t)(rgb[0] * level / 255);
    f.grb[3 * i + 2] = (uint8_t)(rgb[2] * level / 255);
}

void segment(Frame& f, int seg, const uint8_t rgb[3], int level) {
    for (int i = 0; i < kRing[seg].count; ++i) put(f, kRing[seg].first + i, rgb, level);
}

// The first n segments of the ring.
void segments(Frame& f, int n, const uint8_t rgb[3], int level) {
    for (int s = 0; s < n && s < kSegments; ++s) segment(f, s, rgb, level);
}

void fill(Frame& f, const uint8_t rgb[3], int level) { segments(f, kSegments, rgb, level); }

const uint8_t kRed[3] = {255, 0, 0}, kGreen[3] = {0, 255, 0}, kAmber[3] = {255, 120, 0},
              kWhite[3] = {255, 255, 255}, kCyan[3] = {0, 200, 255};

// The breathing level at nowMs; true while it dips. While it holds, *wait
// is cut to the next dip.
bool breathe(uint32_t nowMs, int* level, uint32_t* wait) {
    uint32_t t = nowMs % kBreathMs, hold = kBreathMs - kBreathDipMs;
    if (t < hold) {
        if (hold - t < *wait) *wait = hold - t;
        return false;
    }
    float x = (float)(t - hold) / kBreathDipMs;   // 0..1: down and up again, smoothly
    *level = (int)(*level * (1 - (1 - kBreathLow) * (1 - cosf(2 * (float)M_PI * x)) / 2));
    return true;
}

// Where LED j of segment k sits round the ring, in segments.
float place(int k, int j) {
    return kRing[k].count == 1 ? (float)k : k + (j ? kPairApart : -kPairApart) / 2;
}
constexpr float kSoft = 0.6f;   // a sweep's front fades each LED in over this much of a segment
constexpr float kSweepEnd = kSegments - 1 + kPairApart / 2 + kSoft;   // the front past the last LED

// Everything behind the front (in segments) lit, the LEDs at the front
// fading in.
void sweep(Frame& f, float front, const uint8_t rgb[3], int level) {
    for (int k = 0; k < kSegments; ++k)
        for (int j = 0; j < kRing[k].count; ++j) {
            float a = front - place(k, j);
            if (a > 0) put(f, kRing[k].first + j, rgb, a >= kSoft ? level : (int)(level * a / kSoft));
        }
}

// The error pattern at phase t (ms); true if it moves.
bool drawError(Frame& f, Error e, uint32_t t, int level) {
    switch (e) {
        case Error::LowBattery:   // two short red blinks a second
            t %= 1000;
            if (t < 120 || (t >= 240 && t < 360)) fill(f, kRed, level);
            return true;
        case Error::RadioFault:
            fill(f, kRed, level);
            return false;
        case Error::Offline:   // one second amber, one off
            if (t % 2000 < 1000) fill(f, kAmber, level);
            return true;
        case Error::None:
            break;
    }
    return false;
}

// The charge gauge; true if it moves.
bool drawGauge(Frame& f, Charge c, int pct, uint32_t nowMs, int level, uint32_t* wait) {
    const uint8_t* rgb = c == Charge::Pre ? kAmber : c == Charge::Cold ? kCyan : c == Charge::Paused ? kWhite : kGreen;
    bool breathing = c == Charge::Charging || c == Charge::Pre;
    bool moving = breathing && breathe(nowMs, &level, wait);
    if (c == Charge::Full || pct < 0) pct = 100;   // percent unknown: the whole ring
    int n = (pct * kSegments + 50) / 100;
    n = n < 1 ? 1 : n > kSegments ? kSegments : n;
    segments(f, n - 1, rgb, level);
    if (c != Charge::Cold || nowMs % 2000 < 1000) segment(f, n - 1, rgb, level);   // cold: the top one blinks
    return moving || c == Charge::Cold;
}

}  // namespace

int estimateMa(const Frame& f) {
    int sum = 0;
    for (uint8_t v : f.grb) sum += v;
    return sum * kChannelMa / 255 + kLeds * kIdleMa;
}

Error topError(const Status& s) {
    if (s.lowBattery) return Error::LowBattery;
    if (s.radioFault) return Error::RadioFault;
    if (s.offline) return Error::Offline;
    return Error::None;
}

void Player::boot(uint32_t nowMs) { boot_.start(nowMs); }
void Player::ready(uint32_t nowMs) { ready_.start(nowMs); }
void Player::pass(uint8_t slot, uint32_t nowMs) {
    passSlot_ = slot;
    pass_.start(nowMs);
}
void Player::raceState(uint8_t state, uint32_t nowMs) {
    if (state) {
        stop_.on = false;
        start_.start(nowMs);
    } else if (race_) {
        start_.on = false;
        stop_.start(nowMs);
    }
    race_ = state;
}
void Player::selfTestBuzzer(uint32_t nowMs) { testTones_.start(nowMs); }
void Player::selfTestLeds(uint32_t nowMs) { testWalk_.start(nowMs); }
void Player::lab(const Lab& l, uint32_t nowMs) {
    labLook_ = l;
    lab_.start(nowMs);
}

uint32_t Player::render(uint32_t nowMs, const Look& look, const Status& status, Frame& out) const {
    out = Frame();
    int pct = look.brightness > 100 ? 100 : look.brightness;
    int level = look.maxLevel * pct / 100;
    bool moving = false;
    uint32_t wait = kIdle;

    // LEDs
    if (lab_.active(nowMs, kLabMs)) {
        for (int i = 0; i < kLeds; ++i) put(out, i, labLook_.rgb[i], labLook_.level);
    } else if (testWalk_.active(nowMs, kTestWalkMs)) {
        int at = (int)((nowMs - testWalk_.startMs) / kTestStepMs);
        for (int i = 0; i <= at; ++i) {
            const uint8_t* rgb = i == 0 ? kRed : i % 5 == 0 ? kGreen : kWhite;
            segment(out, i, rgb, i == at ? level : level / 5);
        }
        moving = true;
    } else if (status.lights == Lights::Off) {
        // dark: the 5 V rail may be off
    } else if (status.turningOff) {   // red, draining from the full ring each second
        sweep(out, kSweepEnd * (1000 - nowMs % 1000) / 1000, kRed, level);
        moving = true;
    } else if (start_.active(nowMs, kStartMs)) {
        // A start light: a third of the ring red per beep, then all green.
        uint32_t t = nowMs - start_.startMs;
        if (t >= 1500) fill(out, kGreen, level);
        else
            segments(out, kSegments * (int)(t / 500 + 1) / 3, kRed, level);
        moving = true;
    } else if (stop_.active(nowMs, kStopMs)) {
        fill(out, kWhite, level);
        moving = true;
    } else if (pass_.active(nowMs, look.flashMs)) {
        const uint8_t* c = look.pilot && passSlot_ < look.pilots ? look.pilot[passSlot_]
                           : look.pilot && look.pilots ? look.pilot[0] : kWhite;
        fill(out, c, level);
        moving = true;
    } else if (boot_.active(nowMs, kBootMs)) {
        sweep(out, kSweepEnd * (nowMs - boot_.startMs) / kBootMs, kWhite, level);
        moving = true;
    } else if (status.lights == Lights::EventsOnly) {
        Error e = topError(status);
        if (e != Error::None) {   // a short blip of the error, then dark
            uint32_t t = nowMs % kBlipEveryMs;
            if (t < kBlipMs) moving = true, drawError(out, e, t, level);
            else if (kBlipEveryMs - t < wait) wait = kBlipEveryMs - t;
        }
    } else if (topError(status) != Error::None) {
        moving = drawError(out, topError(status), nowMs, level);
    } else if (status.charge != Charge::None) {
        moving = drawGauge(out, status.charge, status.batPct, nowMs, level, &wait);
    } else {
        fill(out, look.idle, level);
    }

    // The current limit, for any frame.
    int sum = 0;
    for (uint8_t v : out.grb) sum += v;
    int allowed = (look.budgetMa - kLeds * kIdleMa) * 255 / kChannelMa;
    if (allowed < 0) allowed = 0;
    if (sum > allowed) {
        for (uint8_t& v : out.grb) v = (uint8_t)(v * allowed / sum);
        out.limited = true;
    }

    // Buzzer
    if (testTones_.active(nowMs, kTestTonesMs)) {
        out.toneHz = toneAt(kTestTones, nowMs - testTones_.startMs);
        moving = true;
    } else if (look.beep) {
        if (start_.active(nowMs, kStartMs)) out.toneHz = toneAt(kStartTones, nowMs - start_.startMs);
        else if (stop_.active(nowMs, kStopMs)) out.toneHz = toneAt(kStopTones, nowMs - stop_.startMs);
        else if (ready_.active(nowMs, kReadyMs)) out.toneHz = toneAt(kReadyTones, nowMs - ready_.startMs);
        else if (pass_.active(nowMs, kPassBeepMs)) out.toneHz = toneAt(kPassTones, nowMs - pass_.startMs);
        moving |= ready_.active(nowMs, kReadyMs) || pass_.active(nowMs, kPassBeepMs);
    }
    return moving ? kFast : wait;
}

}  // namespace sig
