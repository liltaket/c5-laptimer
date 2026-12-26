// What GET and POST /api/laps answer, for the mock server (mock_laps.py). The
// timer's own code saves some days of flying on a flash in memory
// (lap_saver.h). The base station's copies them and answers over its link to
// the timer's end of it, with nothing lost on the air. Nothing about the laps
// is made up here but who flew when.
//
//   laps_host <kind> <timer|dongle> <now, ms since 1970> <boot>
//
// Then a line for each request, "<ms since the last> <GET|POST> <form or ->",
// and one for each answer: "<status> <JSON>".
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../../basestation/common/base_link.h"
#include "../../basestation/common/lap_copy.h"
#include "../../basestation/common/voice_flash.h"
#include "../src/lap_json.h"
#include "../src/lap_saver.h"
#include "../test/fake_lap_flash.h"

using laps::Place;
using laps::Record;

namespace {

constexpr unsigned kTimerBlocks = 32, kDongleBlocks = voiceFlash::kLapsSize / laps::kBlock;   // lap_flash.cpp, lap_part.cpp
constexpr uint32_t kMinute = 60000, kHour = 60 * kMinute;
const uint16_t kChannels[] = {5658, 5695, 5760, 5806};

struct Timer : laps::Source {
    FakeFlash flash{kTimerBlocks};
    std::unique_ptr<laps::Saver> saver{new laps::Saver};
    uint16_t start = 0, next = 1, flown = 0;
    uint32_t ms = 0;
    int64_t utc = 0;
    uint8_t source = 1;   // walltime::From, 0: the time is not known
    bool borrowed = false;
    std::map<uint16_t, Record> held;
    std::vector<racelogic::Round> rounds;
    unsigned random = 12345;

    uint16_t nextPass() override { return next; }
    bool pass(uint16_t number, Record* out) override { return held.count(number) && (*out = held[number], true); }
    bool roundAfter(const uint32_t* afterMs, Record* out) override {
        for (const racelogic::Round& r : rounds)
            if (!afterMs || r.startMs > *afterMs) return *out = laps::roundRecord(start, r, false), true;
        return false;
    }
    bool roundEnd(uint32_t startMs, Record* out) override {
        for (const racelogic::Round& r : rounds)
            if (r.startMs == startMs && r.endMs) return *out = laps::roundRecord(start, r, true), true;
        return false;
    }
    bool lent() override { return borrowed; }
    bool date(Record* out) override { return source && laps::dateRecord(start, ms, utc, source, out); }

    void begin(uint16_t boot, uint32_t offMs) {
        start = boot, next = 1, ms = 0, utc += offMs;
        held.clear(), rounds.clear();
        saver.reset(new laps::Saver);
        if (!saver->begin(flash, 77)) abort();
        saver->started(start);
    }
    void to(uint32_t at) {
        while (ms < at) {
            const uint32_t step = std::min<uint32_t>(100, at - ms);
            ms += step, utc += step;
            saver->tick(ms, *this, laps::Quiet::May::Yes);
        }
    }
    void idle(uint32_t forMs) { to(ms + forMs); }
    unsigned any(unsigned below) { return random = random * 1103515245 + 12345, (random >> 16) % below; }
    // Peaks are multiples of 4, as the receiver's are: laprf::kDoubt is the lowest bit.
    // Each of the pilots flies so many laps after the first pass; their passes in order.
    std::vector<std::pair<uint32_t, uint8_t>> passes(unsigned pilots, unsigned count) {
        std::vector<std::pair<uint32_t, uint8_t>> at;
        for (uint8_t seat = 0; seat < pilots; ++seat) {
            uint32_t t = ms + 2500 + 700 * seat;
            for (unsigned i = 0; i <= count; ++i) at.push_back({t, seat}), t += 17500 + 900 * seat + any(3800);
        }
        return std::sort(at.begin(), at.end()), at;
    }
    void fly(unsigned pilots, unsigned count) {
        for (const auto& [at, seat] : passes(pilots, count)) {
            to(at);
            held[next] = laps::passRecord(start, next, seat, at, (uint16_t)(4 * (450 + any(225))), kChannels[seat]);
            ++next, ++flown;
        }
        idle(8000);
    }
    void round(uint16_t n, unsigned pilots, uint8_t count, bool final = false) {
        idle(3000);
        racelogic::Round r;
        r.n = n, r.final = final, r.laps = count, r.holeshot = true, r.minLapDs = 40, r.startMs = ms;
        rounds.push_back(r);
        fly(pilots, count);
        rounds.back().endMs = ms;
        idle(90000);
    }
};

struct Dongle {
    Timer& timer;
    FakeFlash flash{kDongleBlocks};
    base::LapCopy copy;
    base::Link link;
    gate::Station station;
    uint32_t now = 1000;
    bool heard = true;

    explicit Dongle(Timer& t) : timer(t), station(gate::kDefaultNet, t.start) {}
    gate::SavedPage page(Place before) {   // as lap_log.cpp has it
        gate::SavedPage p;
        const laps::Saved s = timer.saver->saved();
        p.before = before, p.area = s.area, p.clearing = s.clearing, p.missing = s.waiting || s.lost;
        p.count = (uint8_t)std::max(0, timer.saver->store().run(before, p.records, gate::kSavedPerReply, &p.first));   // the flash here never fails
        return p;
    }
    // What the link reads in the timer's idle hours, at once.
    void read(unsigned asks) {
        for (Place ask = 0; asks--;) {
            const base::LapCopy::Next next = copy.add(page(ask), link.timerId());
            for (unsigned i = 0; i < 4; ++i) copy.tick(now += 100, true);
            if (!next.ask) return;
            ask = next.before;
        }
    }
    void run(uint32_t forMs) {
        for (uint32_t step = 0; step < forMs; step += 10) {
            now += 10;
            if (step % 100 == 0) timer.idle(100), copy.tick(now, true);
            uint8_t data[sx::kMaxPayload];
            const size_t n = link.poll(now, data, sizeof data);
            if (!n) continue;
            link.sendDone(true, now);
            lorapkt::Packet packet;
            gate::Poll poll;
            if (!heard || !lorapkt::decode(data, n, packet) || !gate::decodePoll(packet, poll) || poll.net != station.net()) continue;
            const bool fresh = station.accept(poll);
            Place before;
            uint16_t area;
            const laps::Saved saved = timer.saver->saved();
            if (fresh && gate::clearSavedArgs(poll, &area, &before) && area == saved.area) timer.saver->askClear(before);
            gate::State state;
            state.nowMs = timer.ms, state.slotsCurrent = true;
            state.givesSaved = saved.works, state.savedAt = saved.newest ? (uint8_t)saved.newest : 0xFF;
            gate::SavedPage answer;
            if (poll.cmd == gate::kCmdGetSaved && gate::savedArgs(poll, &before)) answer = page(before), state.saved = &answer;
            if (fresh && station.answers(poll, state)) station.done(poll);
            uint8_t out[sx::kMaxPayload];
            const size_t m = station.reply(poll, state, 1, out, sizeof out);
            if (m) link.received(out, m, -70, 9.5f, now);
        }
    }
};

// The kinds are told in mock_laps.py.
void days(Timer& t) {
    // Three days ago: laps for a while, then three rounds and a final.
    t.fly(3, 9), t.idle(6 * kMinute), t.fly(2, 6), t.idle(10 * kMinute);
    for (uint16_t n = 1; n <= 3; ++n) t.round(n, 3, 4);
    t.round(4, 3, 5, true);
    t.idle(kHour);
    // Two days ago, where it never learned the time.
    t.begin(t.start + 1, 22 * kHour);
    t.source = 0, t.fly(1, 11), t.idle(kHour), t.source = 1;
    // Yesterday it stayed on: a morning, a loan, and two race sessions in the evening.
    t.begin(t.start + 1, 14 * kHour);
    t.fly(2, 14), t.idle(5 * kHour);
    t.borrowed = true, t.idle(1000), t.fly(2, 5), t.borrowed = false;
    t.idle(4 * kHour);
    t.round(1, 4, 3), t.round(2, 4, 3), t.idle(20 * kMinute), t.round(1, 4, 5);
    t.idle(kHour);
}
bool plan(const char* kind, Timer& t, uint16_t boot, Dongle* d) {
    const auto is = [&](const char* k) { return !strcmp(kind, k); };
    if (is("empty")) return t.begin(boot, 0), true;
    if (is("many")) {
        t.begin(2000, 0);
        for (unsigned day = 0; day < 40; ++day) {
            if (day) t.begin((uint16_t)(2000 + day), 20 * kHour);
            for (unsigned pack = 0; pack < 6; ++pack) t.fly(3, 11), t.idle(5 * kMinute);
        }
        return t.begin(boot, 20 * kHour), true;
    }
    if (!is("days") && !is("part")) return false;
    t.begin(3000, 0), days(t);
    if (is("part") && d) d->read(12), t.fly(3, 30);   // it heard some of them, was away, and has read the newest since
    t.begin(boot, 6 * kHour);   // this start: a morning, and nothing in the last hours
    t.fly(2, 8), t.idle(4 * kHour);
    return true;
}

void answer(int status, const std::string& json) { printf("%d %s\n", status, json.c_str()), fflush(stdout); }
// The timer's own page: webui.cpp's loop, over the code that writes each part.
std::string own(Timer& t, long before) {
    char part[lapjson::kPartCap];
    lapjson::saved(t.saver->saved(), part, sizeof part);
    std::string out = std::string("{\"saved\":") + part;
    if (before >= 0) {
        Record r;
        unsigned n = 0;
        out += ",\"laps\":[";
        for (Place at = (Place)before; n < base::kSavedPerAnswer && t.saver->store().before(&at, &r) > 0; ++n)
            lapjson::record(at, r, part, sizeof part), out += n ? "," : "", out += part;
        out += n == base::kSavedPerAnswer ? "],\"more\":true" : "],\"more\":false";
    }
    return out + "}";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 5) return fprintf(stderr, "laps_host <kind> <timer|dongle> <now> <boot>\n"), 2;
    const char* kind = argv[1];
    const bool dongle = !strcmp(argv[2], "dongle");
    const uint16_t boot = (uint16_t)atoi(argv[4]);
    static Timer t;
    static Dongle d(t);
    if (strcmp(kind, "broken") && !d.copy.begin(d.flash, 78)) return 1;
    // Flown once to learn how long it takes, and again so that it ends now.
    {
        static Timer dry;
        if (strcmp(kind, "broken") && !plan(kind, dry, boot, nullptr)) return fprintf(stderr, "no such kind: %s\n", kind), 2;
        t.utc = atoll(argv[3]) - dry.utc;
    }
    if (strcmp(kind, "broken")) plan(kind, t, boot, &d);
    t.start = boot;
    d.station = gate::Station(gate::kDefaultNet, boot);
    d.link.keepLaps(d.copy);
    d.heard = strcmp(kind, "part");
    if (!d.heard) d.link.pair(seal::Pair(), [](uint8_t* out, size_t n) { memset(out, 0, n); }, 0x1A2B3C4D);   // whose laps they are it knows from its pairing alone
    if (strcmp(kind, "broken")) d.read(d.heard ? 4000 : 14);
    if (dongle && d.heard) d.run(70000);   // the link is quiet for a minute before it asks what it has not, and clears nothing until then
    char line[256], method[8], form[200];
    unsigned long passed;
    while (fgets(line, sizeof line, stdin)) {
        if (sscanf(line, "%lu %7s %199s", &passed, method, form) != 3) return 2;
        const char* f = strcmp(form, "-") ? form : "";
        const uint32_t ms = (uint32_t)std::min<unsigned long>(passed, 60000);
        if (dongle) {
            d.run(ms);
            static char out[16384];
            size_t len = 0;
            const int status = d.link.api(method, "/api/laps", f, d.now, out, sizeof out, &len);
            answer(status, std::string(out, len));
            continue;
        }
        t.idle(ms);
        long n = -1;
        const bool named = sscanf(f, strcmp(method, "POST") ? "before=%ld" : "clear=%ld", &n) == 1;
        if (!strcmp(method, "GET")) answer(200, own(t, n));
        else if (!named || n < 1) answer(400, "{\"ok\":false,\"error\":\"need clear=<newest>\"}");
        else t.saver->askClear((Place)n), answer(200, "{\"ok\":true}");
    }
    return 0;
}
