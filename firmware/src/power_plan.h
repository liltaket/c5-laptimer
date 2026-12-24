// What runs, by what goes on now: the one place that decides it. Each part of
// the timer looks up its own column and does what it says (saving::parts()).
// A part may do more than that when it has to (gps_nap.h keeps the GPS on
// until it has the time), never less. Each saving has its own switch, and the
// power log says which were in use (mode_record.h).
//
// When it rests: rest_logic.h. No ESP-IDF here: test/test_power_plan.cpp.
#pragma once

#include <stdint.h>

#include "hw_json.h"

namespace plan {

enum class Now : uint8_t {
    Outside,   // PoE, USB or a source not known, or a network cable in use
    Awake,     // on battery
    Rest,
};

enum class Gps : uint8_t { On, NowAndThen, Off };          // now and then: gps_nap.h
enum class Cable : uint8_t { Always, Often, Seldom };      // how it is looked for: eth_power.h

struct Parts {
    Gps gps;
    Cable cable;
};

constexpr Parts kTable[] = {
    /* Outside */ {Gps::On, Cable::Always},
    /* Awake   */ {Gps::NowAndThen, Cable::Seldom},
    /* Rest    */ {Gps::Off, Cable::Seldom},
};

// A base station heard this recently talks to the timer. Without one a cable
// is the only way in, and is looked for often.
constexpr uint32_t kBaseMs = 60000;

struct Facts {
    bool outside = true;
    bool resting = false;
    bool base = false;   // heard within kBaseMs
};

inline Now now(const Facts& f) { return f.outside ? Now::Outside : f.resting ? Now::Rest : Now::Awake; }

inline Parts parts(const Facts& f, const hw::SavingSettings& s) {
    Parts p = kTable[(int)now(f)];
    if (!s.gpsSleep) p.gps = Gps::On;
    if (!s.ethOff) p.cable = Cable::Always;
    if (p.cable == Cable::Seldom && !f.base) p.cable = Cable::Often;
    return p;
}

// The savings in use, for the power log.
constexpr uint8_t kGps = 1, kCable = 2;
inline uint8_t savings(const Parts& p) {
    return (uint8_t)((p.gps != Gps::On ? kGps : 0) | (p.cable != Cable::Always ? kCable : 0));
}

}  // namespace plan
