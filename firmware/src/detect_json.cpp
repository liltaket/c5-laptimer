#include "detect_json.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "form.h"

namespace detectjson {
namespace {

const char* boolText(bool b) { return b ? "true" : "false"; }

size_t fitted(int n, size_t cap) { return n < 0 || (size_t)n >= cap ? 0 : (size_t)n; }

// A level in wire units, or null while it is not known.
int level(char* out, size_t cap, const char* key, float v) {
    if (isnan(v)) return snprintf(out, cap, ",\"%s\":null", key);
    return snprintf(out, cap, ",\"%s\":%.0f", key, (double)v);
}

// A 0 or 1 field into *flag and `bit` of has; false if present but neither.
bool flag(const char* form, const char* key, bool* value, uint8_t* has, uint8_t bit) {
    long v;
    if (!form::integer(form, key, &v)) return true;
    if (v != 0 && v != 1) return false;
    *value = v == 1;
    *has |= bit;
    return true;
}

// A field in lo..hi; false if present but out of range.
bool ranged(const char* form, const char* key, long lo, long hi, uint16_t* value, uint8_t* has, uint8_t bit) {
    long v;
    if (!form::integer(form, key, &v)) return true;
    if (v < lo || v > hi) return false;
    *value = (uint16_t)v;
    *has |= bit;
    return true;
}

}  // namespace

size_t settings(const detect::Common& c, char* out, size_t cap) {
    return fitted(snprintf(out, cap, "\"mode\":\"%s\",\"linked\":%s,\"adapt\":%s,\"sens\":%u,\"drop\":%u",
                           detect::modeName(c.mode), boolText(c.linked), boolText(c.set.adapt), c.set.sens, c.set.drop),
                  cap);
}

size_t seat(const detect::SeatView& v, char* out, size_t cap) {
    size_t n = 0;
    auto add = [&](int w) {
        if (w < 0 || (size_t)w >= cap - n) {
            n = cap;   // marks it as not fitting
            return;
        }
        n += (size_t)w;
    };
    const char* state = detect::stateName(v.state);
    const char* quote = state ? "\"" : "";
    add(snprintf(out, cap, "{\"state\":%s%s%s,\"held\":%u,\"own\":%s,\"adapt\":%s,\"sens\":%u,\"drop\":%u", quote,
                 state ? state : "null", quote, v.held, boolText(v.own), boolText(v.set.adapt), v.set.sens,
                 v.set.drop));
    if (n < cap) add(level(out + n, cap - n, "enter", v.enter));
    if (n < cap) add(level(out + n, cap - n, "exit", v.exit));
    if (n < cap) add(level(out + n, cap - n, "floor", v.floor));
    if (n < cap) add(level(out + n, cap - n, "peak", v.peak));
    if (n < cap) add(snprintf(out + n, cap - n, ",\"cal\":\"%s\"", detect::calName(v.cal)));
    if (n < cap) {
        if (v.hasCalAt) add(snprintf(out + n, cap - n, ",\"cal_at\":%llu", (unsigned long long)(v.calAtUs / 1000)));
        else add(snprintf(out + n, cap - n, ",\"cal_at\":null"));
    }
    if (n < cap) {
        const char* e = detect::calErrorName(v.error);
        if (e) add(snprintf(out + n, cap - n, ",\"cal_err\":\"%s\"}", e));
        else add(snprintf(out + n, cap - n, ",\"cal_err\":null}"));
    }
    return n < cap ? n : 0;
}

const char* changeFromForm(const char* form, detect::Change* out) {
    detect::Change c = {};
    c.seat = -1;
    long seat;
    if (form::integer(form, "seat", &seat)) {
        if (seat < 0 || seat >= (long)detect::kSeats) return "seat must be 0-7";
        c.seat = (int8_t)seat;
    }
    if (!flag(form, "linked", &c.linked, &c.has, detect::Change::kLinked) ||
        !flag(form, "own", &c.own, &c.has, detect::Change::kOwn) ||
        !flag(form, "adapt", &c.adapt, &c.has, detect::Change::kAdapt))
        return "linked, own and adapt are 0 or 1";
    char mode[8];
    if (form::text(form, "mode", mode, sizeof mode)) {
        if (!strcmp(mode, "manual")) c.mode = detect::Mode::Manual;
        else if (!strcmp(mode, "auto")) c.mode = detect::Mode::Auto;
        else if (!strcmp(mode, "tuned")) c.mode = detect::Mode::Tuned;
        else return "mode is manual, auto or tuned";
        c.has |= detect::Change::kMode;
    }
    if (!ranged(form, "sens", detect::kMinSens, detect::kMaxSens, &c.sens, &c.has, detect::Change::kSens))
        return "sens must be 64-2560";
    if (!ranged(form, "drop", detect::kMinDrop, detect::kMaxDrop, &c.drop, &c.has, detect::Change::kDrop))
        return "drop must be 16-2048";
    if (!ranged(form, "peak", 0, 4095, &c.peak, &c.has, detect::Change::kPeak)) return "peak must be 0-4095";
    if (c.seat < 0 && (c.has & (detect::Change::kOwn | detect::Change::kPeak))) return "own and peak need a seat";
    if (!c.has) return "nothing to change";
    *out = c;
    return nullptr;
}

const char* calibrationFromForm(const char* form, detect::Mode mode, uint8_t seatsOn, detect::Change* out) {
    char seat[8], step[8];
    if (!form::text(form, "seat", seat, sizeof seat) || !form::text(form, "step", step, sizeof step))
        return "need seat (0-7 or all) and step (floor, fly or cancel)";
    detect::Change c = {};
    c.calibrate = true;
    c.seat = -1;
    if (!strcmp(step, "floor")) c.step = detect::Step::Floor;
    else if (!strcmp(step, "fly")) c.step = detect::Step::Fly;
    else if (!strcmp(step, "cancel")) c.step = detect::Step::Cancel;
    else return "step is floor, fly or cancel";
    if (c.step != detect::Step::Cancel && mode != detect::Mode::Tuned) return "only in mode tuned";
    if (!strcmp(seat, "all")) {
        c.seats = 0xFF;
    } else {
        char* end = nullptr;
        long n = strtol(seat, &end, 10);
        if (end == seat || *end || n < 0 || n >= (long)detect::kSeats) return "seat must be 0-7 or all";
        c.seats = (uint8_t)(1u << n);
    }
    if (c.step != detect::Step::Cancel) c.seats &= seatsOn;
    if (!c.seats) return "no such seat is on";
    *out = c;
    return nullptr;
}

}  // namespace detectjson
