// The LEDs' moments, played with the timer's own code (src/signals.cpp) and
// written as frames for tools/led_film.py to draw:
//   led_film <moment>  -> stdout: one line per frame, "ms rrggbb..." for the
//                         ring's LEDs
//   led_film           -> the moments' names and lengths
// Frames come every kSliceMs, as the scan lets the LED task run (c5lt.h).
#include <stdio.h>
#include <string.h>

#include "signals.h"

#ifndef LED_FILM_OLD
#define LED_FILM_OLD 0   // 1: against the signals.h before scenes, to compare
#endif

namespace {

constexpr uint32_t kSliceMs = 10;
const uint8_t kColours[8][3] = {{255, 0, 0},   {255, 80, 0},  {255, 176, 0}, {0, 255, 0},
                                {0, 255, 160}, {0, 80, 255}, {110, 0, 255}, {255, 0, 120}};

struct Stage {
    sig::Player player;
    sig::Status status;
    sig::Look look;
    uint32_t t = 0, nextMs = 0;
    sig::Frame frame;
#if LED_FILM_OLD
    sig::Smoother smooth;
#endif

    Stage() {
        look.pilot = kColours;
        look.pilots = 8;
        look.maxLevel = sig::kMaxLevelPoe;
        look.budgetMa = sig::kBudgetMaPoe;
    }
    void charging(int pct) {
        status.charge = sig::Charge::Charging;
        status.batPct = (int8_t)pct;
    }
    void full() {
        status.charge = sig::Charge::Full;
        status.batPct = 100;
    }
    void pass(int channel) { player.pass((uint8_t)(channel - 1), t); }
    void staged(uint32_t startMs) {
        (void)startMs;
#if !LED_FILM_OLD
        player.raceStaged(startMs);
#endif
    }
    void calledOff() {
#if !LED_FILM_OLD
        player.raceCalledOff(t);
#endif
    }
    void step(bool print) {
        if ((int32_t)(t - nextMs) >= 0) {
            uint32_t wait = player.render(t, look, status, frame);
#if LED_FILM_OLD
            if (smooth.apply(frame, t) && wait > sig::kFrameMs) wait = sig::kFrameMs;
#endif
            nextMs = t + wait;
        }
        if (print) {
            printf("%lu ", (unsigned long)t);
            for (int i = sig::kRing[0].first; i < sig::kLeds; ++i)
                printf("%02x%02x%02x", frame.grb[3 * i + 1], frame.grb[3 * i], frame.grb[3 * i + 2]);
            putchar('\n');
        }
        t += kSliceMs;
    }
#if !LED_FILM_OLD
    sig::BaseWatch watch;
    uint32_t polls = 0;
    void base(bool here) {   // as leds.cpp looks, and a poll every 2 s
        if (here && t % 2000 == 0) ++polls;
        if (t % 100 == 0) status.baseLost = watch.lost(t, polls), touch();
    }
#endif
    void touch() { nextMs = t; }   // an event wakes the LED task
};

struct Moment {
    const char* name;
    uint32_t warmMs, ms;   // played before the film starts, and filmed
    void (*at)(Stage&, uint32_t ms);   // before each frame; ms from the film's start, wrapping below it
};

#define AT(when) if (ms == (uint32_t)(when) && (s.touch(), true))

const Moment kMoments[] = {
    {"plug-in", 0, 11000, [](Stage& s, uint32_t ms) {
         AT(0) s.player.hold(), s.charging(62);
         AT(800) s.player.fadeIn(s.t);
     }},
    {"pass-charging", 8000, 9000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.charging(62);
         AT(1000) s.pass(4);
         AT(4500) s.pass(6);
     }},
    {"passes-together", 8000, 6000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.full();
         AT(1000) s.pass(1);
         AT(1120) s.pass(6);
         AT(3300) s.pass(3);
         AT(3350) s.pass(5);
         AT(3400) s.pass(8);
     }},
    {"race", 8000, 16000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.full();
         AT(500) s.staged(s.t + 3700);
         AT(4200) s.player.raceState(1, s.t);
         AT(8000) s.pass(2);
         AT(8900) s.pass(6);
         AT(11500) s.pass(6);
         AT(12500) s.player.raceState(0, s.t);
     }},
    {"livetime-start", 8000, 6000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.full();
         AT(1000) s.player.raceState(1, s.t);
     }},
    {"called-off", 8000, 6000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.full();
         AT(500) s.staged(s.t + 9000);
         AT(3500) s.calledOff();
     }},
    {"start-in-warning", 8000, 13000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.full(), s.status.offline = true;
         AT(4000) s.staged(s.t + 3000);
         AT(7000) s.player.raceState(1, s.t);
         AT(10500) s.player.raceState(0, s.t);
     }},
    {"failed-and-ready", 8000, 9000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.full(), s.status.radioFault = true;
         AT(4500) s.status.radioFault = false, s.staged(s.t + 4000);
         AT(8500) s.player.raceState(1, s.t);
     }},
    {"start-while-failed", 8000, 7000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.full(), s.status.radioFault = true;
         AT(500) s.staged(s.t + 3000);
         AT(3500) s.player.raceState(1, s.t);
     }},
    {"update-then-race", 8000, 14000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.full();
         AT(500) s.staged(s.t + 5000);
         AT(2500) s.calledOff(), s.status.updating = true;
         AT(5000) s.pass(1);   // not shown: the update has the ring
         AT(10000) s.status.updating = false;   // interrupted
     }},
    {"night-race", 8000, 11000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.full(), s.look.maxLevel = sig::kNightLevelPoe, s.player.raceState(1, s.t);
         AT(9000) s.pass(6);
     }},
    {"night-charging", 8000, 9000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.charging(62), s.look.maxLevel = sig::kNightLevelPoe;
     }},
#if !LED_FILM_OLD
    // The base station was here, and is unplugged.
    {"base-lost", 90000, 26000, [](Stage& s, uint32_t ms) { s.base((int32_t)ms < -6000); }},
    {"base-lost-charging", 90000, 26000, [](Stage& s, uint32_t ms) {
         AT(-90000) s.charging(62);
         s.base((int32_t)ms < -6000);
     }},
    // It is in use with another timer, and looks in for a while.
    {"base-looks-in", 8000, 30000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.charging(62);
         s.base(ms >= 1000 && ms < 9000);
     }},
    {"no-network-charging", 8000, 13000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.charging(62), s.status.offline = true;
     }},
    // A timer of somebody else comes near, a pass, and it is alone again.
    {"whose", 8000, 20000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.charging(62);
         AT(2000) s.status.whose = sig::Owner::Blue;
         AT(6000) s.pass(4);
         AT(14000) s.status.whose = sig::Owner::None;
     }},
#endif
    {"not-charging", 8000, 9000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.charging(62);
#if LED_FILM_OLD
         AT(1000) s.status.charge = sig::Charge::Cold;
#else
         AT(1000) s.status.charge = sig::Charge::Held;
#endif
         AT(6000) s.status.charge = sig::Charge::Paused;
     }},
#if !LED_FILM_OLD
    {"pairing", 8000, 32000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.charging(62), s.status.pairing = sig::Pairing::Open;
         AT(5000) {
             const sig::RowColour row[] = {sig::RowColour::Blue, sig::RowColour::Red, sig::RowColour::Red, sig::RowColour::Yellow};
             memcpy(s.status.row, row, sizeof row);
             s.status.pairing = sig::Pairing::Row;
         }
         AT(17000) s.status.pairing = sig::Pairing::Tried;
         AT(27000) s.status.pairing = sig::Pairing::Open;
     }},
#endif
    {"low-battery-off", 8000, 9000, [](Stage& s, uint32_t ms) {
         AT(-8000) s.status.lowBattery = true, s.status.battery = true;
         AT(5000) s.status.turningOff = true;
     }},
};

}  // namespace

int main(int argc, char** argv) {
    for (const Moment& m : kMoments) {
        if (argc < 2) {
            printf("%s %lu\n", m.name, (unsigned long)m.ms);
            continue;
        }
        if (strcmp(argv[1], m.name)) continue;
        Stage s;
        const uint32_t total = m.warmMs + m.ms;
        while (s.t < total) {
            const uint32_t ms = s.t - m.warmMs;
            m.at(s, ms);
            s.step(s.t >= m.warmMs);
        }
        return 0;
    }
    return argc >= 2;
}
