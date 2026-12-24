#include "sim_mode.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../firmware/src/form.h"

namespace sim {
namespace {

constexpr uint32_t kMagic = 0x53494D32;

uint32_t checkOf(const Kept& k) {   // FNV-1a
    uint32_t h = 2166136261u ^ kMagic;
    auto over = [&h](const void* from, size_t n) {
        for (const auto* p = static_cast<const uint8_t*>(from); n--; ++p) h = (h ^ *p) * 16777619u;
    };
    over(&k.choice, sizeof k.choice);
    over(&k.planned, sizeof k.planned);
    over(&k.inARow, sizeof k.inARow);
    over(&k.back, sizeof k.back);
    return h;
}
bool good(const Kept& k) { return k.magic == kMagic && k.check == checkOf(k) && !k.choice.pilot[goggles::kIdLen]; }

struct Said {
    const char* state;
    const char* text;
};
Said stateOf(const View& v) {
    if (!v.answers) return {"no_receiver", "the receiver board does not answer"};
    if (v.taken && v.status.radio == Radio::Dead) return {"no_radio", "the receiver board's radio does not answer it"};
    if (!v.taken || v.status.radio == Radio::Off) return {"starting", "the receiver board starts its radio"};
    switch (v.status.state) {
    case elrs::State::Nothing: return {"nothing", "no handset is heard"};
    case elrs::State::Unmatched:
        return {"unmatched", "something sends in this rate's rhythm, but nothing that fits: probably a handset with another "
                             "binding phrase or ExpressLRS version, or one that is armed and sends no sync packets"};
    case elrs::State::Following: return {"following", "the handset is followed"};
    case elrs::State::Lost: return {"lost", "the handset was followed and is not heard any more"};
    case elrs::State::OtherRate: return {"other_rate", "the handset said that it changes to another packet rate"};
    }
    return {"unknown", ""};
}

struct Out {
    char* text;
    size_t cap, at = 0;
    void add(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(text + at, cap - at, fmt, ap);
        va_end(ap);
        if (n > 0) at = at + (size_t)n < cap ? at + (size_t)n : cap - 1;
    }
    void delays(const char* name, const Delays& d) {
        if (d.count())
            add("\"%s\":{\"mean\":%lu,\"p99\":%lu,\"max\":%lu}", name, (unsigned long)d.mean(),
                (unsigned long)d.percentile99(), (unsigned long)d.largest());
        else add("\"%s\":null", name);
    }
};

}  // namespace

void keep(Kept* ram, const Choice& c, bool restarts) {
    forget(ram);
    ram->choice = c;
    ram->planned = restarts;
    ram->check = checkOf(*ram);
    ram->magic = kMagic;
}

void forget(Kept* ram) { memset(static_cast<void*>(ram), 0, sizeof *ram); }

void steady(Kept* ram) {
    if (!good(*ram) || !ram->inARow) return;
    ram->inARow = 0;
    ram->check = checkOf(*ram);
}

uint16_t timesBack(const Kept& ram) { return good(ram) ? ram.back : 0; }

Start atStart(Kept* ram, bool powerCut, Choice* out) {
    if (powerCut || !good(*ram)) return forget(ram), Start::Normal;
    const bool planned = ram->planned;
    if (!planned && ++ram->inARow > kInARowMost) return forget(ram), Start::GivenUp;
    if (!planned && ram->back < 0xFFFF) ++ram->back;
    ram->planned = false;
    ram->check = checkOf(*ram);
    *out = ram->choice;
    return planned ? Start::Planned : Start::Back;
}

const char* readRequest(const char* form, const goggles::Settings& pilots, Request* out) {
    long on, reset, controller;
    if (form::integer(form, "reset", &reset)) {
        if (reset != 1) return "reset must be 1";
        out->what = Request::Reset;
        return nullptr;
    }
    if (form::integer(form, "controller", &controller)) {
        if (controller < 0 || controller > 1) return "controller must be 1 or 0";
        out->what = Request::Controller;
        out->keep = controller;
        return nullptr;
    }
    if (!form::integer(form, "on", &on) || on < 0 || on > 1) return "on must be 1 or 0";
    if (!on) {
        out->what = Request::Off;
        return nullptr;
    }
    Request r;
    r.what = Request::On;
    if (!pilots.any()) return "no pilot has a UID yet: set one for the goggles first";
    if (!form::text(form, "pilot", r.choice.pilot, sizeof r.choice.pilot)) return "pilot must say whose UID to follow";
    if (pilots.find(r.choice.pilot) < 0) return "this pilot has no UID: set it for the goggles first";
    char name[12] = {};
    const elrs::Rate* rate = &kBoardRate;
    // form::text() is false for a name too long as well: not to be taken for none.
    if ((form::text(form, "rate", name, sizeof name) || strstr(form, "rate=")) && !(rate = elrs::rateNamed(name)))
        return "no such rate";
    if (rate != &kBoardRate) return "the receiver board cannot receive this rate, only lora500";
    r.choice.rate = rate->number;
    *out = r;
    return nullptr;
}

bool canFollow(const char* info) {
    constexpr size_t n = sizeof kModemName - 1;
    return !strncmp(info, kModemName, n) && info[n] == ' ' && atoi(info + n + 1) >= (int)kFollowsFrom;
}

const char* boardAgainst(const char* info) {
    if (!*info) return "the receiver board has not said yet what it runs: try again in a few seconds";
    return canFollow(info) ? nullptr : "the receiver board's firmware is too old to follow a handset: flash it first";
}

size_t describe(const View& v, const Pad* pad, char* out, size_t cap) {
    Out o{out, cap};
    o.add("{\"on\":%s,\"controller\":%s,\"restarting\":%s,\"refused\":", v.on ? "true" : "false",
          v.controller ? "true" : "false", v.restarting ? "true" : "false");
    if (v.refused) o.add("\"%s\"", v.refused);
    else o.add("null");
    o.add(",\"receiver\":{\"firmware\":\"%s\",\"can_follow\":%s}", v.board, canFollow(v.board) ? "true" : "false");
    if (!v.on) {
        o.add("}");
        return o.at;
    }

    Said said = stateOf(v);
    const elrs::Rate* rate = elrs::rateNumbered(v.choice.rate);
    o.add(",\"pilot\":\"%s\",\"rate\":\"%s\",\"state\":\"%s\",\"text\":\"%s\",\"came_back\":%u,\"usb\":%s,", v.choice.pilot,
          rate ? rate->name : "", said.state, said.text, v.back, v.usb ? "true" : "false");
    o.add("\"resting\":%s,\"channels\":[", pad->resting() ? "true" : "false");
    for (unsigned i = 0; i < elrs::kControls; ++i) o.add("%s%u", i ? "," : "", pad->channels()[i]);
    o.add("],\"first_us\":");
    if (v.firstUs) o.add("%lu,", (unsigned long)v.firstUs);
    else o.add("null,");
    o.add("\"uart\":{\"baud\":%lu,\"broken\":%lu},", (unsigned long)v.baud, (unsigned long)v.broken);
    if (v.answers && v.taken && rate) {
        const elrs::Rate* other = elrs::rateNumbered(v.status.otherRate);
        o.add("\"handset\":{\"switches\":\"%s\",\"silent_every\":%u,\"ppm\":%d,\"other_rate\":", v.status.switches ? "hybrid" : "wide",
              v.status.silentEvery, v.status.ppm);
        if (v.status.otherRate) o.add("%u", v.status.otherRate);
        else o.add("null");
        if (other) o.add(",\"other_rate_name\":\"%s\"", other->name);
        o.add("},");
    } else {
        o.add("\"handset\":null,");
    }
    if (v.answers && v.taken && v.counted && rate) {
        const elrs::Counts& c = v.status.counts;
        o.add("\"by_rate\":{\"slot_us\":%u,\"air_us\":%u,\"expected\":%lu,\"received\":%lu,\"lost\":%lu,"
              "\"gaps\":%lu,\"longest_gap\":%lu,\"longest_gap_us\":%lu,\"times_lost\":%lu,\"syncs\":%lu,\"failed\":%lu},",
              rate->slotUs, rate->airUs, (unsigned long)c.expected, (unsigned long)c.received,
              (unsigned long)(c.expected - c.received), (unsigned long)c.gaps, (unsigned long)c.longestGap,
              (unsigned long)c.longestGap * rate->slotUs, (unsigned long)c.timesLost, (unsigned long)c.syncs,
              (unsigned long)c.failed);
    } else {
        o.add("\"by_rate\":null,");
    }
    const Times& t = pad->times();
    o.add("\"packets\":%lu,\"reports\":%lu,\"replaced\":%lu,\"delay_us\":{", (unsigned long)pad->packets(),
          (unsigned long)t.total.count(), (unsigned long)pad->replaced());
    o.delays("held", t.held);
    o.add(",");
    o.delays("wire", t.wire);
    o.add(",");
    o.delays("to_usb", t.toUsb);
    o.add(",");
    o.delays("to_computer", t.toComputer);
    o.add(",");
    o.delays("total", t.total);
    o.add("}}");
    return o.at;
}

}  // namespace sim
