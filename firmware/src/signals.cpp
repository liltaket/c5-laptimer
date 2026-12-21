#include "signals.h"

#include <math.h>
#include <string.h>

namespace sig {
namespace {

constexpr uint16_t kLow = 2000, kMid = 2700, kHigh = 3400;   // the buzzer is loudest near 2.7 kHz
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
              kWhite[3] = {255, 255, 255}, kCyan[3] = {0, 200, 255}, kOrange[3] = {255, 50, 0},
              kViolet[3] = {140, 0, 255};

// Transitions: every change of light eases in and out (smoothstep) and is
// scaled by perceived brightness (gamma 2.2), so it fades rather than
// snapping or looking linear.
float ease(float x) { return x <= 0 ? 0 : x >= 1 ? 1 : x * x * (3 - 2 * x); }
int shade(int level, float x) { return x <= 0 ? 0 : x >= 1 ? level : (int)(level * powf(x, 2.2f) + 0.5f); }
// A light that is on for lenMs from t = 0: rising over riseMs, falling over
// the last fallMs, eased; 0..1.
float envelope(int32_t t, int32_t lenMs, int32_t riseMs, int32_t fallMs) {
    if (t < 0 || t >= lenMs) return 0;
    if (t < riseMs) return ease((float)t / riseMs);
    if (t > lenMs - fallMs) return ease((float)(lenMs - t) / fallMs);
    return 1;
}

// The breathing level at nowMs; true while it dips. While it holds, *wait
// is cut to the next dip.
bool breathe(uint32_t nowMs, int* level, uint32_t* wait) {
    uint32_t t = nowMs % kBreathMs, hold = kBreathMs - kBreathDipMs;
    if (t < hold) {
        if (hold - t < *wait) *wait = hold - t;
        return false;
    }
    float x = (float)(t - hold) / kBreathDipMs;   // 0..1: down and up again, smoothly
    *level = shade(*level, 1 - (1 - kBreathLow) * (1 - cosf(2 * (float)M_PI * x)) / 2);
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
            if (a > 0) put(f, kRing[k].first + j, rgb, shade(level, ease(a / kSoft)));
        }
}

// The error pattern at phase t (ms); true if it moves.
bool drawError(Frame& f, Error e, uint32_t t, int level) {
    switch (e) {
        case Error::LowBattery: {   // two short red blinks a second
            int32_t u = (int32_t)(t % 1000);
            float x = envelope(u, kBlink2Ms, 40, 90) + envelope(u - 240, kBlink2Ms, 40, 90);
            fill(f, kRed, shade(level, x));
            return true;
        }
        case Error::RadioFault:
            fill(f, kRed, level);
            return false;
        case Error::BaseLost:   // the same in violet
            fill(f, kViolet, shade(level, envelope((int32_t)(t % 2000), 1000, kRiseMs, kFallMs)));
            return true;
        case Error::Offline:   // one second amber, one off
            fill(f, kAmber, shade(level, envelope((int32_t)(t % 2000), 1000, kRiseMs, kFallMs)));
            return true;
        case Error::None:
            break;
    }
    return false;
}

// The charge gauge; true if it moves.
bool drawGauge(Frame& f, Charge c, int pct, uint32_t nowMs, int level, uint32_t* wait) {
    const uint8_t* rgb = c == Charge::Pre    ? kAmber
                         : c == Charge::Cold ? kCyan
                         : c == Charge::Hot  ? kOrange
                         : c == Charge::Paused ? kWhite
                                               : kGreen;
    bool held = c == Charge::Cold || c == Charge::Hot;
    bool breathing = c == Charge::Charging || c == Charge::Pre;
    bool moving = breathing && breathe(nowMs, &level, wait);
    if (c == Charge::Full || pct < 0) pct = 100;   // percent unknown: the whole ring
    int n = (pct * kSegments + 50) / 100;
    n = n < 1 ? 1 : n > kSegments ? kSegments : n;
    segments(f, n - 1, rgb, level);
    // held off for the temperature: the top one blinks
    segment(f, n - 1, rgb, held ? shade(level, envelope((int32_t)(nowMs % 2000), 1000, kRiseMs, kFallMs)) : level);
    return moving || held;
}

}  // namespace

int estimateMa(const Frame& f) {
    int sum = 0;
    for (uint8_t v : f.grb) sum += v;
    return sum * kChannelMa / 255 + kLeds * kIdleMa;
}

bool Smoother::apply(Frame& f, uint32_t nowMs) {
    // At most one frame's time: after a long still spell the first step of
    // a change is as small as any other.
    uint32_t dt = nowMs - lastMs_ < kFrameMs ? nowMs - lastMs_ : kFrameMs;
    lastMs_ = nowMs;
    float a = (float)dt / (kSmoothMs / 3);   // the share of the way, this step
    bool moving = false;
    for (int i = 0; i < 3 * kLeds; ++i) {
        int target = f.grb[i], last = last_[i], v = last + (int)((target - last) * a);
        if (v == last && target != last) v += target > last ? 1 : -1;   // always some way
        moving |= v != target;
        last_[i] = (uint8_t)v;
        f.grb[i] = (uint8_t)v;
    }
    return moving;
}

void drawUpdating(Frame& f, uint32_t nowMs, int level) {
    f = Frame();
    const float head = (float)(nowMs % kUpdateSpinMs) * kSegments / kUpdateSpinMs;
    constexpr float kTail = 3.0f;
    for (int k = 0; k < kSegments; ++k)
        for (int j = 0; j < kRing[k].count; ++j) {
            float d = head - place(k, j);
            while (d < 0) d += kSegments;
            while (d >= kSegments) d -= kSegments;
            if (d < kTail) put(f, kRing[k].first + j, kCyan, shade(level, ease(1.0f - d / kTail)));
        }
}

Error topError(const Status& s) {
    if (s.lowBattery) return Error::LowBattery;
    if (s.radioFault) return Error::RadioFault;
    if (s.offline) return Error::Offline;
    if (s.baseLost) return Error::BaseLost;
    return Error::None;
}

void Player::fadeIn(uint32_t nowMs) {
    held_ = false;
    fadeIn_.start(nowMs);
}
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
    } else if (status.updating) {   // cyan chase: hides lost-link/offline blinks during an update
        drawUpdating(out, nowMs, level);
        moving = true;
    } else if (start_.active(nowMs, kStartMs)) {
        // A start light: a third of the ring red per beep, then all green.
        int32_t t = (int32_t)(nowMs - start_.startMs);
        if (t >= 1500) {
            fill(out, kGreen, shade(level, envelope(t - 1500, (int32_t)kStartMs - 1500, 60, kFallMs)));
        } else {
            int third = t / 500, lit = kSegments * third / 3;   // the thirds before, then this one easing in
            segments(out, lit, kRed, level);
            float x = ease((float)(t % 500) / 120);
            for (int k = lit; k < kSegments * (third + 1) / 3; ++k) segment(out, k, kRed, shade(level, x));
        }
        moving = true;
    } else if (stop_.active(nowMs, kStopMs)) {
        fill(out, kWhite, shade(level, envelope((int32_t)(nowMs - stop_.startMs), kStopMs, 60, kFallMs)));
        moving = true;
    } else if (pass_.active(nowMs, look.flashMs)) {
        const uint8_t* c = look.pilot && passSlot_ < look.pilots ? look.pilot[passSlot_]
                           : look.pilot && look.pilots ? look.pilot[0] : kWhite;
        int32_t len = look.flashMs;
        fill(out, c, shade(level, envelope((int32_t)(nowMs - pass_.startMs), len, 30, len * 2 / 5)));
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
    } else if (race_) {   // a race running: the idle colour breathes
        int still = level * kStillPct / 100;
        moving = breathe(nowMs, &still, &wait);
        fill(out, look.idle, still);
    } else if (status.charge != Charge::None) {
        moving = drawGauge(out, status.charge, status.batPct, nowMs, level * kStillPct / 100, &wait);
    } else if (!status.battery) {
        fill(out, look.idle, level * kStillPct / 100);
    }

    if (held_) {
        out = Frame();
        moving = false;
    } else if (fadeIn_.active(nowMs, kFadeInMs)) {
        int k = shade(256, ease((float)(nowMs - fadeIn_.startMs) / kFadeInMs));
        for (uint8_t& v : out.grb) v = (uint8_t)(v * k / 256);
        moving = true;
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
    return moving ? kFrameMs : wait;
}

}  // namespace sig
