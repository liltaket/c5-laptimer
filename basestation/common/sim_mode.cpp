#include "sim_mode.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../../firmware/src/form.h"

namespace sim {
namespace {

constexpr uint32_t kMagic = 0x53494D31;

uint32_t checkOf(const Choice& c) {   // FNV-1a
    uint32_t h = 2166136261u ^ kMagic;
    const auto* p = reinterpret_cast<const uint8_t*>(&c);
    for (size_t i = 0; i < sizeof c; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

struct Said {
    const char* state;
    const char* text;
};
Said stateOf(const View& v) {
    Board b = boardOf(v.board);
    if (b == Board::Modem) return {"wrong_firmware", "the receiver board runs the modem's firmware: flash the simulator's"};
    if (b == Board::Other) return {"wrong_firmware", "the receiver board runs a firmware this base station does not know"};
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

void leave(Handover* ram, const Choice& c) {
    ram->choice = c;
    ram->check = checkOf(c);
    ram->magic = kMagic;
}

bool collect(Handover* ram, Choice* out) {
    Choice c = ram->choice;
    bool good = ram->magic == kMagic && ram->check == checkOf(c) && !c.pilot[goggles::kIdLen];
    memset(static_cast<void*>(ram), 0, sizeof *ram);
    if (good) *out = c;
    return good;
}

const char* readRequest(const char* form, const goggles::Settings& pilots, Request* out) {
    long on, reset;
    if (form::integer(form, "reset", &reset)) {
        if (reset != 1) return "reset must be 1";
        out->what = Request::Reset;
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

Board boardOf(const char* info) {
    if (!*info) return Board::Unknown;
    if (!strncmp(info, kSimName, sizeof kSimName - 1)) return Board::Sim;
    return strncmp(info, kModemName, sizeof kModemName - 1) ? Board::Other : Board::Modem;
}

const char* against(const Normal& n) {
    if (n.race) return n.race;
    if (n.roundOn) return "a round is staged or runs: stop it first";
    if (n.timerUpdate) return "the timer's update is running";
    if (n.ownUpdate) return "the base station is changing its own firmware: try again in a minute";
    switch (n.board) {
    case Board::Sim: return nullptr;
    case Board::Unknown: return "the receiver board has not said yet what it runs: try again in a few seconds";
    default: return "the receiver board does not run the simulator's firmware: flash it first";
    }
}

size_t describe(const View& v, const Pad& pad, char* out, size_t cap) {
    Out o{out, cap};
    Board b = boardOf(v.board);
    o.add("{\"on\":%s,\"restarting\":%s,\"refused\":", v.on ? "true" : "false", v.restarting ? "true" : "false");
    if (v.refused) o.add("\"%s\"", v.refused);
    else o.add("null");
    o.add(",\"receiver\":{\"firmware\":\"%s\",\"runs\":\"%s\"}", v.board,
          b == Board::Sim ? "simulator" : b == Board::Modem ? "modem" : "unknown");
    if (!v.on) {
        o.add("}");
        return o.at;
    }

    Said said = stateOf(v);
    const elrs::Rate* rate = elrs::rateNumbered(v.choice.rate);
    uint32_t ageMs = (v.nowUs - pad.lastAtUs()) / 1000;
    bool following = v.answers && v.taken && v.status.radio == Radio::On && v.status.state == elrs::State::Following;
    o.add(",\"pilot\":\"%s\",\"rate\":\"%s\",\"state\":\"%s\",\"text\":\"%s\",\"usb\":%s,", v.choice.pilot,
          rate ? rate->name : "", said.state, said.text, v.usb ? "true" : "false");
    if (pad.any()) {
        o.add("\"holding\":%s,\"channels\":[", !following || ageMs >= kHoldingMs ? "true" : "false");
        for (unsigned i = 0; i < elrs::kControls; ++i) o.add("%s%u", i ? "," : "", pad.channels()[i]);
        o.add("],");
    } else {
        o.add("\"holding\":false,\"channels\":null,");
    }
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
    const Times& t = pad.times();
    o.add("\"packets\":%lu,\"reports\":%lu,\"replaced\":%lu,\"delay_us\":{", (unsigned long)pad.packets(),
          (unsigned long)t.total.count(), (unsigned long)pad.replaced());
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
