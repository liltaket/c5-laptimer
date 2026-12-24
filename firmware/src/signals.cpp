#include "signals.h"

#include <string.h>

namespace sig {
namespace {

constexpr uint32_t kOne = 65535;
constexpr uint32_t kIdle = 500;
constexpr uint16_t kLow = 2000, kMid = 2700, kHigh = 3400;   // the buzzer is loudest near 2.7 kHz

struct Step {
    uint32_t atMs, ms;
    uint16_t hz;
};
const Step kTestTones[] = {{0, 200, kLow}, {300, 200, kMid}, {600, 200, kHigh}};
const Step kStartTones[] = {{0, kStartToneMs, kHigh}};
const Step kStopTones[] = {{0, kStopToneMs, kLow}};
const Step kReadyTones[] = {{0, 100, kMid}, {150, 150, kHigh}};
const Step kPassTones[] = {{0, kPassBeepMs, kMid}};

template <size_t N>
uint16_t toneAt(const Step (&steps)[N], uint32_t t) {
    for (const Step& s : steps)
        if (t >= s.atMs && t < s.atMs + s.ms) return s.hz;
    return 0;
}

const uint8_t kRed[3] = {255, 0, 0}, kGreen[3] = {0, 255, 0}, kAmber[3] = {255, 120, 0},
              kWhite[3] = {255, 255, 255}, kCyan[3] = {0, 200, 255}, kViolet[3] = {140, 0, 255},
              kBlue[3] = {0, 0, 255};
const uint8_t (*const kRowRgb[])[3] = {&kRed, &kAmber, &kBlue, &kWhite};   // by RowColour

constexpr uint32_t isqrt(uint32_t v) {
    uint32_t r = 0;
    for (uint32_t bit = 1u << 30; bit; bit >>= 2) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
    }
    return r;
}
// The perceived amount (0-65535) of a level of 255, and back in 1/65536ths.
constexpr uint32_t rootOf(uint32_t level) { return isqrt(level * 16843009u); }
constexpr uint32_t mul(uint32_t a, uint32_t b) { return a * b / kOne; }   // 0-65535 each
constexpr uint32_t light(uint32_t root) { return (root * root) >> 16; }
constexpr uint32_t kStill = rootOf(255 * kStillPct / 100), kGlow = rootOf(255 * kGlowPct / 100);

uint32_t lerp(uint32_t a, uint32_t b, uint32_t x) {
    return a <= b ? a + mul(b - a, x) : a - mul(a - b, x);
}
uint32_t part(uint32_t t, uint32_t of) { return t >= of ? kOne : t * kOne / of; }   // t below 65 s
uint32_t ease(uint32_t x) {   // 3x^2 - 2x^3
    const uint32_t x2 = mul(x, x);
    return 3 * x2 - 2 * mul(x2, x);
}
// Up and down again over len: 0 at both ends, full in the middle.
uint32_t swell(uint32_t t, uint32_t len) {
    if (t >= len) return 0;
    const uint32_t half = len / 2;
    return ease(part(t < half ? t : len - t, half));
}
uint32_t towards(uint32_t from, uint32_t to, uint32_t step) {
    if (from < to) return to - from > step ? from + step : to;
    return from - to > step ? from - step : to;
}

// Relative luminance of a colour, 0-65535, by the LEDs' typical 250, 700 and
// 150 mcd.
uint32_t luminance(const Px& p) { return (4 * light(p.c[0]) + 10 * light(p.c[1]) + 2 * light(p.c[2])) / 16; }

Px dim(const Px& p, uint32_t amount) {
    return {{(uint16_t)mul(p.c[0], amount), (uint16_t)mul(p.c[1], amount), (uint16_t)mul(p.c[2], amount)}};
}
bool same(const Px& a, const Px& b) { return !memcmp(a.c, b.c, sizeof a.c); }
bool black(const Px& p) { return !(p.c[0] | p.c[1] | p.c[2]); }

// Where LED j of segment k sits round the ring, in hundredths of a segment.
int place(int k, int j) { return 100 * k + (kRing[k].count == 1 ? 0 : j ? kPairApart / 2 : -kPairApart / 2); }

// A cyan glow with a brighter light travelling round it: a short soft front
// and a long tail.
void updating(Ring& r, uint32_t phaseMs) {
    constexpr int kTurn = 100 * kSegments, kFront = 130, kTail = 480;
    constexpr uint32_t kFloor = kOne * 3 / 10;
    const int head = (int)(phaseMs % kUpdateTurnMs * kTurn / kUpdateTurnMs);
    for (int k = 0; k < kSegments; ++k)
        for (int j = 0; j < kRing[k].count; ++j) {
            const int behind = (head - place(k, j) + 2 * kTurn) % kTurn;   // 0: under the head
            const int ahead = kTurn - behind;
            uint32_t a = 0;
            if (behind < kTail) a = part(kTail - behind, kTail);
            else if (ahead < kFront) a = part(kFront - ahead, kFront);
            r.led[kRing[k].first + j] = px(kCyan, lerp(kFloor, kOne, ease(a)));
        }
}

// The ring as the LEDs take it: at level (perceived), within budgetMa.
void put(Frame& f, const Ring& r, uint32_t level, int budgetMa) {
    uint32_t v[3 * kLeds], sum = 0;   // levels of 255 in 1/65536ths, as GRB
    static const uint8_t kOrder[3] = {1, 0, 2};
    for (int i = 0; i < kLeds; ++i)
        for (int c = 0; c < 3; ++c) sum += v[3 * i + c] = light(mul(r.led[i].c[kOrder[c]], level)) * 255;
    int allowed = (budgetMa - kLeds * kIdleMa) * 255 / kChannelMa;
    if (allowed < 0) allowed = 0;
    f.limited = sum > (uint32_t)allowed << 16;
    const uint32_t scale = f.limited ? (uint32_t)(((uint64_t)allowed << 32) / sum) : 0;   // of 65536
    for (int i = 0; i < kLeds; ++i) {
        // Each LED rounds up at its own point, spread so that LEDs side by
        // side are far apart in it.
        const uint32_t at = (uint32_t)((i * 5 % kRingLeds) * 2 + 1) * 65536 / (2 * kRingLeds);
        for (int c = 0; c < 3; ++c) {
            uint32_t x = v[3 * i + c];
            if (f.limited) x = (uint32_t)(((uint64_t)x * scale) >> 16);
            else x += at;   // the budget has no room to round up in
            x >>= 16;
            f.grb[3 * i + c] = (uint8_t)(x > 255 ? 255 : x);
        }
    }
}

int segmentsLit(const Status& s) {
    const int pct = s.charge == Charge::Full || s.batPct < 0 ? 100 : s.batPct;   // unknown: the whole ring
    const int n = (pct * kSegments + 50) / 100;
    return n < 1 ? 1 : n > kSegments ? kSegments : n;
}

// Where the pairing row is, since its start: which colour, and how long into
// it; -1 while it is dark before the first or after the last.
struct RowAt {
    int colour;
    uint32_t ms;
};
RowAt rowAt(uint32_t since) {
    if (since < kRowLeadMs) return {-1, 0};
    const uint32_t t = (since - kRowLeadMs) % kRowTurnMs;
    const int i = (int)(t / kRowStepMs);
    return {i < kRowColours ? i : -1, t % kRowStepMs};
}

// Scenes that lie over the one below them.
bool overBelow(Scene s) { return s == Scene::Offline || s == Scene::PairOpen || s == Scene::BaseLost; }
bool gauge(Scene s) { return s >= Scene::Charging && s <= Scene::Full; }
bool usesIdle(Scene s) { return s == Scene::Race || s == Scene::Whose || s == Scene::Idle; }

}  // namespace

const uint8_t kOwnerRgb[kOwners][3] = {{0, 0, 255},    {170, 255, 0},   {255, 24, 170},
                                       {24, 170, 255}, {255, 100, 100}, {150, 80, 255}};

int estimateMa(const Frame& f) {
    int sum = 0;
    for (uint8_t v : f.grb) sum += v;
    return sum * kChannelMa / 255 + kLeds * kIdleMa;
}

Px px(const uint8_t rgb[3], uint32_t amount) {
    Px p;
    for (int i = 0; i < 3; ++i) p.c[i] = (uint16_t)mul(rootOf(rgb[i]), amount);
    return p;
}

Px mix(const Px& a, const Px& b, uint32_t x) {
    if (!x || same(a, b)) return a;
    if (x >= kOne) return b;
    Px m;
    for (int i = 0; i < 3; ++i) m.c[i] = (uint16_t)lerp(a.c[i], b.c[i], x);
    if (black(a) || black(b)) return m;   // a fade: already even
    // Between two colours the channels cross where both are low: bring the
    // brightness back to between the two.
    const uint32_t is = isqrt(luminance(m) << 16);
    const uint32_t want = lerp(isqrt(luminance(a) << 16), isqrt(luminance(b) << 16), x);
    if (is < 256) return m;
    for (int i = 0; i < 3; ++i) {
        const uint32_t v = (uint32_t)((uint64_t)m.c[i] * want / is);
        m.c[i] = (uint16_t)(v > kOne ? kOne : v);
    }
    return m;
}

void drawUpdating(Frame& f, uint32_t phaseMs, int level) {
    f = Frame();
    Ring r = {};
    updating(r, phaseMs);
    put(f, r, rootOf((uint32_t)level), kBudgetMaPoe);
}

// ---- layers ----------------------------------------------------------------

void Layer::start(uint32_t atMs, const Px& p, uint32_t riseMs, uint32_t holdMs, uint32_t fallMs) {
    const uint32_t a = alpha(atMs);
    fromPx_ = a ? colour(atMs) : p;
    from_ = (uint16_t)a, peak_ = (uint16_t)kOne;
    px_ = p;
    startMs_ = atMs;
    riseMs_ = (uint16_t)riseMs, holdMs_ = (uint16_t)holdMs, fallMs_ = (uint16_t)fallMs;
    on_ = true;
}

void Layer::cancel(uint32_t nowMs, uint32_t fallMs) {
    const uint32_t a = alpha(nowMs);
    const Px p = colour(nowMs);
    on_ = a != 0;
    if (!on_) return;
    px_ = fromPx_ = p;
    from_ = peak_ = (uint16_t)a;
    startMs_ = nowMs;
    riseMs_ = holdMs_ = 0, fallMs_ = (uint16_t)fallMs;
}

uint32_t Layer::alpha(uint32_t nowMs) const {
    if (!on(nowMs) || !started(nowMs)) return 0;
    uint32_t t = nowMs - startMs_;
    if (t < riseMs_) return lerp(from_, peak_, ease(part(t, riseMs_)));
    t -= riseMs_;
    if (t < holdMs_) return peak_;
    return mul(peak_, kOne - ease(part(t - holdMs_, fallMs_)));
}

Px Layer::colour(uint32_t nowMs) const {
    const uint32_t t = nowMs - startMs_;
    return t < riseMs_ ? mix(fromPx_, px_, ease(part(t, riseMs_))) : px_;
}

bool BaseWatch::lost(uint32_t nowMs, uint32_t polls) {
    if (polls != polls_) {
        if (!here_) cameMs_ = nowMs;
        here_ = true, word_ = false;
        polls_ = polls, heardMs_ = nowMs;
    } else if (here_ && nowMs - heardMs_ >= kBaseGoneMs) {
        here_ = false;
        word_ = heardMs_ - cameMs_ >= kBaseStayMs;
        wordMs_ = nowMs;
    }
    if (word_ && nowMs - wordMs_ >= kBaseWordMs) word_ = false;
    return word_;
}

// ---- what happens ------------------------------------------------------------

void Player::fadeIn(uint32_t nowMs) {
    held_ = leaving_ = false;
    fading_ = true;
    fadeMs_ = nowMs;
}

void Player::fadeOut(uint32_t nowMs) {
    if (leaving_ || held_) return;
    leaving_ = fading_ = true;
    fadeMs_ = nowMs;
}

void Player::pass(uint8_t slot, uint32_t nowMs) {
    if (queued_ < sizeof queue_) queue_[queued_++] = slot;
    beep_.start(nowMs);
    flying_ = true;
    flyingMs_ = nowMs;
}

void Player::raceStaged(uint32_t startMs) {
    staged_ = true;
    stagedMs_ = startMs;
}

void Player::raceCalledOff(uint32_t nowMs) {
    if (!staged_) return;
    staged_ = false;
    go_.cancel(nowMs, 300);
}

void Player::raceState(uint8_t state, uint32_t nowMs) {
    if (state) {
        // The staged round's own start: shown at its time (render).
        const bool own = staged_ && (int32_t)(nowMs - stagedMs_) > -(int32_t)kGoMs;
        if (!own) {
            staged_ = false;
            go_.start(nowMs, px(kGreen), kGoMs, kGoHoldMs, kGoFallMs);
            goDips_ = true;
            start_.start(nowMs);
        }
        stop_.on = false;
    } else if (race_) {
        staged_ = false;
        start_.on = false;
        go_.cancel(nowMs, 300);
        end_.start(nowMs, px(kWhite), kEndRiseMs, kEndHoldMs, kEndFallMs);
        stop_.start(nowMs);
    }
    race_ = state;
}

void Player::lab(const Lab& l, uint32_t nowMs) {
    labLook_ = l;
    lab_.start(nowMs);
}

// ---- what is shown -------------------------------------------------------------

bool Player::holds(Scene s, uint32_t nowMs, const Status& st) const {
    if (st.lights == Lights::EventsOnly && !info(s).whenEventsOnly) return false;
    switch (s) {
    case Scene::Lab: return labOn(nowMs);
    case Scene::SelfTest: return testWalk_.active(nowMs, kTestWalkMs);
    case Scene::LightsOff: return st.lights == Lights::Off;
    case Scene::TurningOff: return st.turningOff;
    case Scene::Updating: return st.updating;
    case Scene::PairRow: return st.pairing == Pairing::Row;
    case Scene::RadioFault: return st.radioFault;
    case Scene::Staged: return staged_ && (int32_t)(nowMs - stagedMs_) < 0;
    case Scene::Race: return race_ || staged_;
    case Scene::PairTried: return st.pairing == Pairing::Tried;
    case Scene::LowBattery: return st.lowBattery;
    case Scene::Offline: return st.offline;
    case Scene::BaseLost: return st.baseLost;
    case Scene::PairOpen: return st.pairing == Pairing::Open;
    case Scene::Whose: return st.whose != Owner::None && !st.battery;
    case Scene::Charging: return st.charge == Charge::Charging;
    case Scene::Held: return st.charge == Charge::Held;
    case Scene::Paused: return st.charge == Charge::Paused;
    case Scene::Full: return st.charge == Charge::Full;
    case Scene::Idle: return !st.battery;
    case Scene::Dark: break;
    }
    return true;
}

Scene Player::next(Scene from, uint32_t nowMs, const Status& status) const {
    for (int i = (int)from; i < kSceneCount; ++i)
        if (holds(kScenes[i].scene, nowMs, status)) return kScenes[i].scene;
    return Scene::Dark;
}

Scene Player::owner(uint32_t nowMs, const Status& status) const { return next(kScenes[0].scene, nowMs, status); }

bool Player::Key::operator==(const Key& o) const {
    return scene == o.scene && below == o.below && lit == o.lit && rowMs == o.rowMs && !memcmp(idle, o.idle, sizeof idle);
}

struct Player::Draw {
    Ring& ring;
    const Key& key;
    uint32_t level, whole;   // to make what stands still whole steps
    uint32_t still;          // the gauge's and the idle colour's amount
    uint32_t everyMs;        // EventsOnly: a blink this often, else 0
    bool moving = false;
    uint32_t wait = kIdle;

    // The colour whose every channel is a whole step for the LEDs.
    Px steps(const Px& p) const {
        if (!whole || !level) return p;
        Px q;
        for (int i = 0; i < 3; ++i) {
            const uint32_t v = (light(mul(p.c[i], level)) * 255 + 32768) >> 16;
            const uint32_t w = (uint32_t)(((uint64_t)rootOf(v) * kOne + level / 2) / level);
            q.c[i] = (uint16_t)lerp(p.c[i], w > kOne ? kOne : w, whole);
        }
        return q;
    }
    void segment(int k, const Px& p) {
        for (int j = 0; j < kRing[k].count; ++j) ring.led[kRing[k].first + j] = p;
    }
    void fill(const Px& p, int n = kSegments) {
        for (int k = 0; k < n; ++k) segment(k, p);
    }
    // A light over what is drawn.
    void over(const Px& p, uint32_t a) {
        for (int k = 0; k < kSegments; ++k)
            for (int j = 0; j < kRing[k].count; ++j) {
                Px& l = ring.led[kRing[k].first + j];
                l = mix(l, p, a);
            }
    }
    // Lit, with a slow dip to low now and then.
    uint32_t breathe(uint32_t sinceMs, uint32_t low) {
        const uint32_t t = sinceMs % kBreathMs, hold = kBreathMs - kBreathDipMs;
        if (t < hold) {
            if (hold - t < wait) wait = hold - t;
            return kOne;
        }
        moving = true;
        return lerp(kOne, low, swell(t - hold, kBreathDipMs));
    }
    // A swell of len once in every period (EventsOnly has its own), 0-65535.
    uint32_t swells(uint32_t sinceMs, uint32_t period, uint32_t len) {
        if (everyMs) period = everyMs;
        const uint32_t t = sinceMs % period;
        if (t < len) moving = true;
        else if (period - t < wait) wait = period - t;
        return swell(t, len);
    }
    // A pulse that never goes quite dark (in EventsOnly, a blink).
    uint32_t pulse(uint32_t sinceMs) { return lerp(everyMs ? 0 : kOne * 4 / 10, kOne, swells(sinceMs, kPulseMs, kPulseMs)); }
};

void Player::drawScene(Draw& d, Scene s, uint32_t since) const {
    switch (s) {
    case Scene::SelfTest:
        for (int i = 0; i < d.key.lit; ++i)
            d.segment(i, px(i == 0 ? kRed : i % 5 == 0 ? kGreen : kWhite, i == d.key.lit - 1 ? kOne : kOne * 9 / 20));
        d.wait = 20;
        break;
    case Scene::Updating:
        updating(d.ring, since);
        d.moving = true;
        break;
    case Scene::PairRow: {
        const RowAt r = rowAt(since);
        if (r.colour >= 0 && r.ms < kRowLitMs) {
            const uint32_t edge = r.ms < kRowLitMs - r.ms ? r.ms : kRowLitMs - r.ms;
            d.fill(px(*kRowRgb[(int)row_[r.colour]], ease(part(edge, kRowEdgeMs))));
        }
        d.moving = true;
        break;
    }
    case Scene::RadioFault:
    case Scene::PairTried: {
        const Px p = px(s == Scene::PairTried ? kViolet : kRed, d.pulse(since));
        for (int k = 0; k < kSegments; k += 2) d.segment(k, p);
        break;
    }
    case Scene::Staged:
        d.fill(d.steps(px(kRed, kStill)));
        break;
    case Scene::Race:
        d.fill(dim(d.steps(px(d.key.idle, kGlow)), d.breathe(since, kOne * 6 / 10)));
        break;
    case Scene::LowBattery:
        d.segment(0, px(kAmber, d.pulse(since)));
        break;
    case Scene::Offline:
    case Scene::BaseLost:
        drawScene(d, d.key.below, since);
        d.over(px(s == Scene::Offline ? kAmber : kViolet), d.swells(since, kSwellEveryMs, kSwellMs));
        break;
    case Scene::PairOpen:   // no warning: lower while quads fly, as the scene below
        drawScene(d, d.key.below, since);
        d.over(px(kWhite, kOne - (kStill - d.still)), d.swells(since, kSwellEveryMs, kSwellMs));
        break;
    case Scene::Charging:
        d.fill(dim(d.steps(px(kGreen, d.still)), d.breathe(since, kOne * 4 / 10)), d.key.lit);
        break;
    case Scene::Held: {
        const Px p = d.steps(px(kWhite, d.still));
        d.fill(p, d.key.lit);
        d.segment(d.key.lit - 1, dim(p, d.breathe(since, kOne * 2 / 10)));
        break;
    }
    case Scene::Paused:
        d.fill(d.steps(px(kWhite, d.still)), d.key.lit);
        break;
    case Scene::Full:
        d.fill(d.steps(px(kGreen, d.still)));
        break;
    case Scene::Whose:
    case Scene::Idle:
        d.fill(d.steps(px(d.key.idle, d.still)));
        break;
    case Scene::Lab:   // render() sends the lab's own values
    case Scene::LightsOff:
    case Scene::TurningOff:
    case Scene::Dark:
        break;
    }
}

void Player::events(Ring& r, uint32_t nowMs, uint32_t amount) const {
    const Layer* layers[] = {&pass_, &end_, &go_};   // the last on top
    for (const Layer* l : layers) {
        const uint32_t a = l->alpha(nowMs);
        if (!a) continue;
        Px p = l->colour(nowMs);
        if (l == &go_ && goDips_ && nowMs - go_.startMs() >= kGoDipAtMs)
            p = dim(p, lerp(kOne, kOne * 3 / 10, swell(nowMs - go_.startMs() - kGoDipAtMs, kGoDipMs)));
        p = dim(p, amount);
        for (const Segment& s : kRing)
            for (int j = 0; j < s.count; ++j) r.led[s.first + j] = mix(r.led[s.first + j], p, a);
    }
}

void Player::nextPass(uint32_t atMs, const Look& look) {
    const uint8_t slot = queue_[0];
    memmove(queue_, queue_ + 1, sizeof queue_ - 1);
    --queued_;
    const uint8_t* c = !look.pilot || !look.pilots ? kWhite : look.pilot[slot < look.pilots ? slot : 0];
    const uint32_t full = pass_.alpha(atMs) ? kPassFlowMs : kPassRiseMs;
    const uint32_t rise = look.flashMs < full ? look.flashMs : full;
    pass_.start(atMs, px(c), rise, look.flashMs - rise, kPassFallMs);
}

// How much of everything shows: the fade in at start, and out at the end.
uint32_t Player::master(uint32_t nowMs) const {
    if (held_) return 0;
    if (leaving_) return kOne - ease(part(nowMs - fadeMs_, kFadeOutMs));
    return fading_ ? ease(part(nowMs - fadeMs_, kFadeInMs)) : kOne;
}

// Or it would be on again when the clock has come round, after 49.7 days.
void Player::forgetEnded(uint32_t nowMs) {
    ready_.forget(nowMs, kReadyMs);
    testTones_.forget(nowMs, kTestTonesMs);
    testWalk_.forget(nowMs, kTestWalkMs);
    lab_.forget(nowMs, kLabMs);
    start_.forget(nowMs, kStartToneMs);
    stop_.forget(nowMs, kStopToneMs);
    beep_.forget(nowMs, kPassBeepMs);
    Layer* layers[] = {&pass_, &end_, &go_};
    for (Layer* l : layers)
        if (!l->on(nowMs)) l->clear();
}

uint32_t Player::render(uint32_t nowMs, const Look& look, const Status& status, Frame& out) {
    out = Frame();
    forgetEnded(nowMs);
    const uint32_t dt = begun_ ? (nowMs - lastMs_ < 40 ? nowMs - lastMs_ : 40) : 0;
    lastMs_ = nowMs;
    bool moving = false;
    uint32_t wait = kIdle;

    // The gliding levels: brightness and daylight; the glow while quads fly;
    // and whole steps once the brightness stands still.
    const uint32_t brightness = look.brightness > 100 ? 100 : look.brightness;
    const uint32_t level = rootOf(look.maxLevel * brightness / 100);
    if (flying_ && nowMs - flyingMs_ >= kFlyingMs) flying_ = false;
    if (flying_ && kFlyingMs - (nowMs - flyingMs_) < wait) wait = kFlyingMs - (nowMs - flyingMs_);
    const uint32_t glow = flying_ ? kOne : 0;
    level_ = begun_ ? towards(level_, level, dt * 45) : level;
    glow_ = begun_ ? towards(glow_, glow, dt * 45) : glow;
    const uint32_t whole = level_ == level && glow_ == glow ? kOne : 0;
    whole_ = begun_ ? towards(whole_, whole, dt * 110) : whole;
    moving |= level_ != level || glow_ != glow || whole_ != whole;

    // The staged round's start, on its time.
    const uint32_t goMs = stagedMs_ - kGoMs / 2;
    if (staged_) {
        if ((int32_t)(nowMs - goMs) >= 0) {
            if (!go_.on(nowMs) || go_.startMs() != goMs) {
                go_.start(goMs, px(kGreen), kGoMs, kGoHoldMs, kGoFallMs);
                goDips_ = false;
                start_.start(stagedMs_);
            }
            if (race_ && (int32_t)(nowMs - stagedMs_) >= 0) staged_ = false;   // the race has it now
        } else if (goMs - nowMs < wait) {
            wait = goMs - nowMs;
        }
    }

    // Passes, one after the other.
    const uint32_t least = look.flashMs < kPassMinMs ? look.flashMs : kPassMinMs;
    while (queued_) {
        if (!pass_.on(nowMs)) nextPass(nowMs, look);
        else if (nowMs - pass_.startMs() >= least) nextPass(nowMs, look);
        else break;
    }

    // A pairing row, new or another one.
    if (status.pairing != Pairing::Row) {
        rowOn_ = false;
    } else if (!rowOn_ || memcmp(row_, status.row, sizeof row_)) {
        rowOn_ = true, rowMs_ = nowMs;
        memcpy(row_, status.row, sizeof row_);
    }

    // The scene, and the blend into it.
    Key key;
    key.scene = owner(nowMs, status);
    if (overBelow(key.scene)) {
        key.below = next(Scene::Whose, nowMs, status);
        if (key.below == Scene::BaseLost) key.below = next(Scene::Idle, nowMs, status);   // one swell at a time
    }
    if (key.scene == Scene::PairRow) key.rowMs = rowMs_;
    const Scene drawn = key.below != Scene::Dark ? key.below : key.scene;
    if (gauge(drawn)) key.lit = (uint8_t)segmentsLit(status);
    if (key.scene == Scene::SelfTest) key.lit = (uint8_t)(1 + (nowMs - testWalk_.startMs) / kTestStepMs);
    if (usesIdle(drawn))
        memcpy(key.idle, status.whose == Owner::None ? look.idle : kOwnerRgb[(int)status.whose - 1], sizeof key.idle);
    const bool withEvents = info(key.scene).events;
    // The row has a level of its own, and so has the blend out of it. What
    // else shows meanwhile is brought down to level_.
    const uint32_t rowLevel = rootOf(look.rowLevel) > level_ ? rootOf(look.rowLevel) : level_;
    const uint32_t lower = rowLevel ? (uint32_t)((uint64_t)level_ * kOne / rowLevel) : kOne;
    if (!begun_ || !(key == key_)) {
        from_ = base_;
        if (!withEvents) events(from_, nowMs, raised_ ? lower : kOne);   // it covers them: from what they show now
        if (key.scene == Scene::PairRow && !raised_)
            for (Px& p : from_.led) p = dim(p, lower);
        blending_ = begun_ && info(key.scene).fadeMs;
        blendMs_ = nowMs;
        if (!begun_ || key.scene != key_.scene) sceneMs_ = nowMs;
        key_ = key;
    }
    raised_ = key.scene == Scene::PairRow || (raised_ && blending_);
    if (!withEvents) {
        queued_ = 0;
        pass_.clear(), end_.clear(), go_.clear();
    }
    begun_ = true;

    if (key.scene == Scene::Lab) {
        for (int i = 0; i < kLeds; ++i)
            for (int c = 0; c < 3; ++c) {
                const uint8_t v = (uint8_t)(labLook_.rgb[i][c] * labLook_.level / 255);
                out.grb[3 * i + (c == 2 ? 2 : 1 - c)] = v;
                const uint32_t p = level_ ? (uint32_t)((uint64_t)rootOf(v) * kOne / level_) : 0;
                base_.led[i].c[c] = (uint16_t)(p > kOne ? kOne : p);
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
        if (held_) memset(out.grb, 0, sizeof out.grb);
    } else {
        Ring ring = {};
        Draw d{ring, key_, level_, whole_, lerp(kStill, kGlow, glow_),
               status.lights == Lights::EventsOnly ? kBlipEveryMs : 0};
        drawScene(d, key.scene, nowMs - (key.scene == Scene::PairRow ? rowMs_ : sceneMs_));
        if (raised_ && key.scene != Scene::PairRow)
            for (Px& p : ring.led) p = dim(p, lower);
        moving |= d.moving;
        if (d.wait < wait) wait = d.wait;
        if (blending_) {
            const uint32_t x = part(nowMs - blendMs_, info(key.scene).fadeMs);
            for (int i = 0; i < kLeds; ++i) ring.led[i] = mix(from_.led[i], ring.led[i], ease(x));
            blending_ = x < kOne;
            moving = true;
        }
        base_ = ring;
        events(ring, nowMs, raised_ ? lower : kOne);
        moving |= pass_.on(nowMs) || end_.on(nowMs) || go_.on(nowMs);

        const uint32_t all = master(nowMs);
        if (fading_) {
            moving = true;
            if (!leaving_ && all == kOne) fading_ = false;
        }
        if (held_) moving = false;
        put(out, ring, mul(raised_ ? rowLevel : level_, all), look.budgetMa);
    }

    // Buzzer
    if (testTones_.active(nowMs, kTestTonesMs)) {
        out.toneHz = toneAt(kTestTones, nowMs - testTones_.startMs);
        moving = true;
    } else if (key.scene == Scene::PairRow) {
        const RowAt r = rowAt(nowMs - rowMs_);
        if (!held_ && !leaving_ && r.colour >= 0 && r.ms < (r.colour ? kRowBeepMs : kRowFirstBeepMs)) out.toneHz = kMid;
    } else if (look.beep) {
        if (start_.active(nowMs, kStartToneMs)) out.toneHz = toneAt(kStartTones, nowMs - start_.startMs);
        else if (stop_.active(nowMs, kStopToneMs)) out.toneHz = toneAt(kStopTones, nowMs - stop_.startMs);
        else if (ready_.active(nowMs, kReadyMs)) out.toneHz = toneAt(kReadyTones, nowMs - ready_.startMs);
        else if (beep_.active(nowMs, kPassBeepMs)) out.toneHz = toneAt(kPassTones, nowMs - beep_.startMs);
        moving |= ready_.active(nowMs, kReadyMs) || beep_.active(nowMs, kPassBeepMs);
    }
    return moving ? kFrameMs : wait;
}

}  // namespace sig
