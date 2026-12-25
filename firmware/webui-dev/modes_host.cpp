// What GET /api/modes answers, for the mock server (mock_modes.py): the
// timer's own code saves some days on a flash in memory, the base station's
// copies them, and the code both share writes the answer. Nothing about the
// log is made up here but what the timer did.
//
//   modes_host <kind> <timer|dongle> <now, ms since 1970> <before>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include "../../basestation/common/lap_copy.h"
#include "../src/mode_json.h"
#include "../src/mode_saver.h"
#include "../test/fake_lap_flash.h"

using laps::Place;
using modes::Mode;
using modes::Why;

namespace {

constexpr unsigned kTimerBlocks = 14, kDongleBlocks = 4;   // lap_flash.cpp, lap_part.cpp
constexpr uint32_t kStep = 1000;

enum class Do { Run, Cut, Restart, Crash, Flat, NoDate, Dated, OutOfReach };
struct Part {
    double hours;
    Do what;
    Mode mode = Mode::Unknown;
    Why why = Why::None;
    double rate = 0;   // of the battery, per cent an hour
};
Part run(double h, Mode m, Why w, double rate) { return {h, Do::Run, m, w, rate}; }
Part rest(double h) { return run(h, Mode::Rest, Why::Idle, -1.5); }
Part awake(double h, Why w) { return run(h, Mode::Awake, w, -14); }
constexpr double kGoingOff = 12 / 3600.0;

void turnOff(std::vector<Part>& p, double hours) {
    p.push_back(run(kGoingOff, Mode::Off, Why::Asked, 0));
    p.push_back({hours - kGoingOff, Do::Cut});
}

// The kinds are told in mock_modes.py.
bool plan(const char* kind, std::vector<Part>& p) {
    const auto is = [&](const char* k) { return !strcmp(kind, k); };
    if (is("days") || is("gap") || is("unheard") || is("undated")) {
        if (is("undated")) p.push_back({0, Do::NoDate});
        p.insert(p.end(), {run(2.6, Mode::Cable, Why::Poe, 32), rest(3.4), awake(1.5, Why::Signal), rest(2.5)});
        turnOff(p, 14);
        p.insert(p.end(), {run(1.4, Mode::Cable, Why::Usb, 30), awake(0.3, Why::Unplugged), rest(6.3), awake(1.5, Why::Race), {1.5, Do::Cut}, awake(0.3, Why::None), rest(3.7)});
        if (is("gap")) p.push_back({0, Do::OutOfReach});
        p.insert(p.end(), {awake(0.1, Why::Command), rest(2.4), awake(0.5, Why::Network)});
        if (!is("unheard")) p.insert(p.end(), {awake(1.25, Why::Network), rest(0.75)});
        return true;
    }
    if (is("crash")) return p = {rest(20), awake(2, Why::Signal), {9 / 3600.0, Do::Crash}, awake(1, Why::None), {5 / 3600.0, Do::Restart}, awake(0.5, Why::None)}, true;
    if (is("loose")) {
        p = {rest(20), awake(1, Why::Command)};
        for (unsigned i = 0; i < 1500; ++i) p.push_back(i % 2 ? awake(2 / 3600.0, Why::None) : run(2 / 3600.0, Mode::Cable, Why::Usb, 0));
        return p.push_back(awake(2, Why::None)), true;
    }
    if (is("flat")) return p = {rest(20), awake(3, Why::Signal), {5, Do::Flat}, run(1, Mode::Cable, Why::Usb, 30)}, true;
    if (is("hidden")) return p = {rest(20), awake(2, Why::Signal), {0, Do::NoDate}, {0.5, Do::Cut}, awake(2, Why::None), {0, Do::Dated}, {0.5, Do::Cut}, awake(1, Why::None)}, true;
    if (is("late")) return p = {rest(20), awake(2, Why::Signal), {0, Do::NoDate}, {8, Do::Cut}, awake(0.5, Why::None)}, true;
    if (is("nobattery")) return p = {run(20, Mode::Cable, Why::Poe, NAN)}, true;
    if (is("long")) {
        for (unsigned day = 0; day < 20; ++day)
            p.insert(p.end(), {rest(9), awake(1, Why::Signal), rest(4), awake(2, Why::Race), rest(4), run(4, Mode::Cable, Why::Usb, 9)});
        return true;
    }
    return false;
}

struct OnFlash : modejson::Log {
    laps::Store& store;
    explicit OnFlash(laps::Store& s) : store(s) {}
    int read(Place before, laps::Placed* out, unsigned n) override {   // as mode_log.cpp has it
        unsigned k = 0;
        int got = 1;
        while (k < n && (got = store.before(&before, &out[k].r)) > 0) out[k++].at = before;
        return got < 0 ? -1 : (int)k;
    }
    bool all(void (*f)(void*, Place, const laps::Record&), void* me) override { return store.all(f, me); }
};
struct Copied : modejson::Log {
    base::LapCopy& copy;
    uint16_t area;
    Copied(base::LapCopy& c, uint16_t a) : copy(c), area(a) {}
    int read(Place before, laps::Placed* out, unsigned n) override { return copy.read(area, before, out, n); }
    bool joined(Place a, Place b) override { return copy.joined(area, a, b); }
    bool all(void (*f)(void*, Place, const laps::Record&), void* me) override { return copy.all(area, f, me); }
};
struct Print : modejson::Out {
    void add(const char* text) override { fputs(text, stdout); }
};

struct Timer : laps::Clock {
    FakeFlash flash{kTimerBlocks}, dongleFlash{kDongleBlocks};
    modes::Kept kept = {0x55555555, 0x55555555, 0x5555};   // as the memory is after a power loss
    modes::Saver saver;
    base::LapCopy copy;
    uint16_t start = 4710;
    uint32_t ms = 0;
    int64_t utc = 0;
    double pct = 22;
    bool dated = true, heard = true;

    bool date(laps::Record* out) override { return dated && laps::dateRecord(start, ms, utc, 2, out); }
    void begin(Why ended) {
        ++start, ms = 0;
        saver = modes::Saver();
        if (!saver.begin(flash, 77, &kept)) abort();
        saver.started(start, ended);
    }
    // As the base station asks: the newest, then what is missing. asks: at most so many times.
    void copyNow(unsigned asks) {
        laps::Place ask = 0;
        while (asks--) {
            gate::SavedPage page;
            page.before = ask, page.area = saver.store().area(), page.missing = saver.missing();
            page.count = (uint8_t)std::max(0, saver.store().run(ask, page.records, gate::kSavedPerReply, &page.first));   // the flash here never fails
            const base::LapCopy::Next next = copy.add(page, 0);
            copy.tick((uint32_t)utc, true);
            if (!next.ask) return;
            ask = next.before;
        }
    }
    void run(uint32_t forMs, const Part& p) {
        for (uint32_t t = 0; t < forMs; t += kStep) {
            ms += kStep, utc += kStep;
            modes::Now n;
            n.mode = p.mode, n.why = p.why, n.seat = p.why == Why::Signal ? 2 : 0;
            if (!isnan(p.rate)) {
                pct = fmin(100, fmax(4, pct + p.rate * kStep / 3600000));
                n.battery = {(uint16_t)(3300 + 9 * pct), (int)lround(pct), true, 34, p.mode == Mode::Cable && pct < 100};
            }
            saver.tick(ms, n, *this, laps::Quiet::May::Yes);
            if (heard && ms % 60000 == 0) copyNow(20);
        }
    }
    void away(uint32_t forMs, Why ended) {
        utc += forMs;
        if (ended == Why::PowerLost) kept = {0x55555555, 0x55555555, 0x5555};
        begin(ended);
    }
};

}  // namespace

int main(int argc, char** argv) {
    std::vector<Part> parts;
    if (argc != 5) return fprintf(stderr, "modes_host <kind> <timer|dongle> <now> <before>\n"), 2;
    const char* kind = argv[1];
    const bool dongle = !strcmp(argv[2], "dongle");
    const int64_t now = atoll(argv[3]);
    const long before = atol(argv[4]);
    Print out;
    modejson::Head head;
    if (!strcmp(kind, "broken")) return !modejson::answer(nullptr, head, before, out);
    static Timer t;
    if (!t.copy.begin(t.dongleFlash, 78)) return 1;
    if (!strcmp(kind, "empty")) {   // nothing copied yet, a timer that is borrowed, or one too old to have it
        Copied none(t.copy, 0);
        return !modejson::answer(&none, head, before, out);
    }
    if (!plan(kind, parts)) return fprintf(stderr, "no such kind: %s\n", kind), 2;
    int64_t lasts = 0;
    const auto msOf = [](const Part& p) { return (int64_t)llround(p.hours * 3600) * 1000; };
    for (const Part& p : parts) lasts += msOf(p);
    t.utc = now - lasts - (!strcmp(kind, "unheard") ? 2 * 3600000 : 0);
    for (const char* c = kind; *c; ++c) t.start = (uint16_t)(t.start * 31 + *c);   // each kind is another timer
    t.begin(Why::PowerLost);
    for (const Part& p : parts) {
        const uint32_t forMs = (uint32_t)msOf(p);
        switch (p.what) {
            case Do::Run: t.run(forMs, p); break;
            case Do::Cut: t.away(forMs, Why::PowerLost); break;
            case Do::Restart: t.away(forMs, Why::Restart); break;
            case Do::Crash: t.away(forMs, Why::Crash); break;
            case Do::Flat: {
                modes::Battery b;
                b.mv = 3280, b.pct = 0;
                t.saver.flat(t.ms, b);
                t.pct = 4;
                t.away(forMs, Why::PowerLost);
                break;
            }
            case Do::NoDate: t.dated = false; break;
            case Do::Dated: t.dated = true; break;
            case Do::OutOfReach: t.heard = false; break;
        }
    }
    const uint16_t area = t.saver.store().area();
    t.copyNow(t.heard ? 200 : 1);   // within reach again: the newest first
    head.newest = dongle ? t.copy.newest(area) : t.saver.store().newest();
    head.all = !t.saver.missing() && (!dongle || t.copy.whole(area));
    head.seen = true, head.start = t.start, head.seenMs = t.ms;
    OnFlash own(t.saver.store());
    Copied copied(t.copy, area);
    return !modejson::answer(dongle ? (modejson::Log*)&copied : &own, head, before, out);
}
