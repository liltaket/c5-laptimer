// Runs a recorded signal (tools/rssi_record.py) through the timer's own LapRF
// core and pass finder, so that pass detection settings can be compared on
// the same real laps.
//
//   pass_replay <recording> [--mode manual|auto|tuned] [--sens dB] [--drop dB]
//               [--peak seat=dB]... [--sweep]
//
// Without --mode it is tuned, which --sens and --peak are for; --drop is
// Manual's, with the thresholds the recording has.
// The recording's notes split it into parts and say how many passes each
// should have (rssi_record.py lists them). --sweep counts the missed and
// extra passes in Tuned over sens, and in Manual with each threshold as far
// under the passes Auto finds, over the pass end.
//
// A recorded point is the lowest, highest and mean of about 20 readings: they
// are played back as one lowest, one highest and the rest level, so passes
// are found as on the timer but their times are good to about 10 ms only.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "detect.h"
#include "laprf_usb.h"

namespace {

constexpr float kDb = detect::kDb;
constexpr unsigned kSeats = laprf::kSeats;

struct Bin {
    double low, high, mean;
    unsigned count;
};
// One round of the timer's stream: a point per seat, ending at endUs.
struct Tick {
    double hostUs = 0, endUs = 0;
    bool afterGap = false;
    bool has[kSeats] = {};
    Bin bins[kSeats] = {};
};
struct Part {
    std::string name = "(start)";
    double startUs = 0;
    int expected[kSeats];
    unsigned byTimer[kSeats] = {};
    double strongest[kSeats] = {};
    detect::Step step = detect::Step::Cancel;   // a calibration that starts here
    Part() { std::fill(expected, expected + kSeats, -1); }
};
struct Recording {
    bool on[kSeats] = {};
    unsigned mhz[kSeats] = {};
    float threshold[kSeats] = {};
    std::vector<Tick> ticks;
    std::vector<Part> parts{1};
    double periodUs = 0;
};

bool fail(const char* what, size_t line) {
    fprintf(stderr, "line %zu: %s\n", line, what);
    return false;
}

// "10 fast laps": every seat; "1=10 2=8 race": those seats.
void readNote(const std::string& text, const Recording& r, Part* p) {
    p->name = text;
    if (text == "fly") p->step = detect::Step::Fly;
    std::istringstream words(text);
    std::string word;
    for (bool first = true; words >> word; first = false) {
        unsigned seat;
        int count, used = 0;
        if (sscanf(word.c_str(), "%u=%d%n", &seat, &count, &used) == 2 && (size_t)used == word.size() && seat >= 1 &&
            seat <= kSeats)
            p->expected[seat - 1] = count;
        else if (first && sscanf(word.c_str(), "%d%n", &count, &used) == 1 && (size_t)used == word.size())
            for (unsigned i = 0; i < kSeats; ++i)
                if (r.on[i]) p->expected[i] = count;
    }
}

// The points were timed as they arrived, a few ms unevenly. The timer sends
// them at a steady pace: follow that, slowly corrected by the arrivals.
void steadyTimes(Recording* r) {
    std::vector<double> steps;
    for (size_t i = 1; i < r->ticks.size(); ++i)
        if (!r->ticks[i].afterGap) steps.push_back(r->ticks[i].hostUs - r->ticks[i - 1].hostUs);
    if (steps.empty()) return;
    double sum = 0;
    for (double s : steps) sum += s;
    r->periodUs = sum / steps.size();
    double t = 0;
    for (size_t i = 0; i < r->ticks.size(); ++i) {
        Tick& k = r->ticks[i];
        if (i == 0 || k.afterGap) t = k.hostUs;
        else t += r->periodUs + 0.02 * (k.hostUs - t - r->periodUs);
        k.endUs = t;
    }
}

bool load(const char* path, Recording* r) {
    std::ifstream in(path);
    if (!in) {
        fprintf(stderr, "cannot read %s\n", path);
        return false;
    }
    std::string text;
    if (!std::getline(in, text) || text != "# c5-laptimer signal 1") return fail("not a signal recording", 1);
    bool gap = false;
    unsigned lastSeat = kSeats;
    for (size_t n = 2; std::getline(in, text); ++n) {
        // A recording cut off by a power loss may end in half a line.
        if (in.eof()) return fail("the last line is cut short: delete it", n);
        std::istringstream line(text);
        std::string kind;
        double us = 0;
        unsigned seat = 0;
        line >> kind;
        if (kind == "seat") {
            unsigned mhz;
            float threshold;
            if (!(line >> seat >> mhz >> threshold) || seat < 1 || seat > kSeats) return fail("bad seat", n);
            r->on[seat - 1] = true;
            r->mhz[seat - 1] = mhz;
            r->threshold[seat - 1] = threshold;
        } else if (kind == "rssi") {
            Bin b;
            if (!(line >> us >> seat >> b.low >> b.high >> b.mean >> b.count) || seat < 1 || seat > kSeats)
                return fail("bad signal point", n);
            if (gap || seat <= lastSeat || r->ticks.empty()) {
                r->ticks.emplace_back();
                r->ticks.back().hostUs = us;
                r->ticks.back().afterGap = gap;
                gap = false;
            }
            lastSeat = seat;
            r->ticks.back().has[seat - 1] = true;
            r->ticks.back().bins[seat - 1] = b;
            Part& p = r->parts.back();
            p.strongest[seat - 1] = std::max(p.strongest[seat - 1], b.high);
        } else if (kind == "pass") {
            if (!(line >> us >> seat) || seat < 1 || seat > kSeats) return fail("bad pass", n);
            ++r->parts.back().byTimer[seat - 1];
        } else if (kind == "note") {
            if (!(line >> us)) return fail("bad note", n);
            std::string note;
            std::getline(line >> std::ws, note);
            r->parts.emplace_back();
            r->parts.back().startUs = us;
            readNote(note, *r, &r->parts.back());
        } else if (kind == "gap") {
            gap = true;
        } else if (kind != "state") {
            return fail("unknown item", n);
        }
    }
    if (r->ticks.empty()) return fail("no signal in it", 1);
    steadyTimes(r);
    return true;
}

struct Found {
    unsigned seat;
    double us;
    float peak, floor, enter;
    size_t part;
};

struct Port : laprf::Port {
    bool write(const uint8_t*, size_t) override { return true; }
    void frequencies(const uint16_t*) override {}
};

struct Pending {
    bool any = false;
    uint64_t us;
    uint16_t peak;
} pending;

struct Setup {
    detect::Mode mode = detect::Mode::Tuned;
    uint16_t sens = detect::kDefaultSens, drop = detect::kDefaultDrop;
    float peaks[kSeats] = {};
    float thresholds[kSeats] = {};   // instead of the recording's, 0: as it is
};

// tops: the usual top of each seat's passes at the end, NaN not known.
std::vector<Found> replay(const Recording& r, const Setup& setup, float* tops = nullptr) {
    Port port;
    detect::Detector detector;
    laprf::Core core(port);
    core.setFinder(&detector);
    detector.begin();
    detector.setMode(setup.mode);
    detect::Settings set;
    set.sens = setup.sens;
    detector.setShared(set);
    detector.setDrop(setup.drop);
    core.onPass = [](uint8_t, uint64_t us, uint16_t peak) { pending = {true, us, peak}; };
    // The timer's clock: the recording's, from one second before it.
    const double zero = r.ticks.front().endUs - 1e6;
    auto clock = [&](double us) { return (uint64_t)std::max(0.0, us - zero); };
    core.begin(0);
    uint8_t seatMask = 0;
    for (unsigned i = 0; i < kSeats; ++i) {
        uint8_t frame[128];
        const float threshold = setup.thresholds[i] > 0 ? setup.thresholds[i] : r.threshold[i];
        size_t n = laprf::rfSetupFrame((uint8_t)(i + 1), r.on[i], (uint16_t)r.mhz[i], threshold, -1, frame,
                                       sizeof frame);
        core.injectFrame(frame, n, 0);
        if (r.on[i]) seatMask |= (uint8_t)(1u << i);
        if (r.on[i] && setup.peaks[i] > 0) detector.setPeak(i, (uint16_t)setup.peaks[i]);
    }
    std::vector<Found> found;
    size_t part = 0;
    for (const Tick& k : r.ticks) {
        while (part + 1 < r.parts.size() && r.parts[part + 1].startUs <= k.endUs) {
            ++part;
            if (r.parts[part].step != detect::Step::Cancel)
                detector.calibrate(seatMask, r.parts[part].step, clock(k.endUs));
        }
        const double startUs = k.endUs - r.periodUs;
        for (unsigned i = 0; i < kSeats; ++i) {
            const Bin& b = k.bins[i];
            if (!k.has[i] || !b.count) continue;
            const double rest = b.count > 2 ? (b.mean * b.count - b.low - b.high) / (b.count - 2) : b.mean;
            for (unsigned j = 0; j < b.count; ++j) {
                const double level = b.count < 3 ? b.mean : j == 0 ? b.low : j == b.count / 2 ? b.high : rest;
                const double raw = std::min(1023.0, std::max(0.0, level / 4));
                pending.any = false;
                core.sample((uint8_t)i, (uint16_t)lround(raw), clock(startUs + r.periodUs * (j + 0.5) / b.count));
                if (!pending.any) continue;
                const detect::SeatView v = detector.view(i);
                Found f = {i, pending.us + zero, (float)pending.peak, v.floor, v.enter, 0};
                // The part the drone was at the gate in, not the one the pass ended in.
                for (size_t p = 0; p < r.parts.size(); ++p)
                    if (r.parts[p].startUs <= f.us) f.part = p;
                found.push_back(f);
            }
        }
        detector.tick(clock(k.endUs));
        core.tick(clock(k.endUs));
    }
    for (unsigned i = 0; tops && i < kSeats; ++i) tops[i] = detector.view(i).peak;
    return found;
}

struct Errors {
    int missed = 0, extra = 0;
};
unsigned countIn(const std::vector<Found>& found, size_t part, unsigned seat) {
    return (unsigned)std::count_if(found.begin(), found.end(),
                                   [&](const Found& f) { return f.part == part && f.seat == seat; });
}
Errors errors(const Recording& r, const std::vector<Found>& found) {
    Errors e;
    for (size_t p = 0; p < r.parts.size(); ++p)
        for (unsigned i = 0; i < kSeats; ++i) {
            if (!r.on[i] || r.parts[p].expected[i] < 0) continue;
            const int off = (int)countIn(found, p, i) - r.parts[p].expected[i];
            if (off < 0) e.missed -= off;
            else e.extra += off;
        }
    return e;
}

void details(const Recording& r, const std::vector<Found>& found) {
    const double zero = r.ticks.front().endUs;
    for (size_t p = 0; p < r.parts.size(); ++p) {
        printf("\n%s\n", r.parts[p].name.c_str());
        for (unsigned i = 0; i < kSeats; ++i) {
            if (!r.on[i]) continue;
            char expected[16] = "-";
            if (r.parts[p].expected[i] >= 0) snprintf(expected, sizeof expected, "%d", r.parts[p].expected[i]);
            printf("  seat %u: found %u, expected %s, the timer itself %u, strongest %.1f dB\n", i + 1,
                   countIn(found, p, i), expected, r.parts[p].byTimer[i], r.parts[p].strongest[i] / kDb);
            double last = NAN;
            for (const Found& f : found) {
                if (f.part != p || f.seat != i) continue;
                char lap[16] = "-";
                if (!isnan(last)) snprintf(lap, sizeof lap, "%.2f", (f.us - last) / 1e6);
                printf("    %8.2f s  lap %6s  peak %.1f dB, %.1f over the floor, counts from %.1f\n",
                       (f.us - zero) / 1e6, lap, f.peak / kDb, (f.peak - f.floor) / kDb, f.enter / kDb);
                last = f.us;
            }
        }
    }
}

bool wireOption(const char* text, uint16_t low, uint16_t high, uint16_t* out) {
    char* end;
    const double db = strtod(text, &end);
    if (end == text || *end || !(db * kDb >= low) || !(db * kDb <= high)) return false;
    *out = (uint16_t)lround(db * kDb);
    return true;
}

int usage() {
    fprintf(stderr, "usage: pass_replay <recording> [--mode manual|auto|tuned] [--sens dB] [--drop dB] [--peak seat=dB]... [--sweep]\n");
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    const char* path = nullptr;
    Setup setup;
    bool sweep = false;
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : "";
        if (option == "--sweep") sweep = true;
        else if (option == "--mode") {
            if (!strcmp(value, "manual")) setup.mode = detect::Mode::Manual;
            else if (!strcmp(value, "auto")) setup.mode = detect::Mode::Auto;
            else if (strcmp(value, "tuned")) return usage();
            ++i;
        } else if (option == "--sens" && wireOption(value, detect::kMinSens, detect::kMaxSens, &setup.sens)) ++i;
        else if (option == "--drop" && wireOption(value, detect::kMinDrop, detect::kMaxDrop, &setup.drop)) ++i;
        else if (option == "--peak") {
            unsigned seat;
            float db;
            if (sscanf(value, "%u=%f", &seat, &db) != 2 || seat < 1 || seat > kSeats || !(db > 0) || db > 63)
                return usage();
            setup.peaks[seat - 1] = db * kDb;
            ++i;
        } else if (option[0] != '-' && !path) path = argv[i];
        else return usage();
    }
    if (!path) return usage();
    Recording r;
    if (!load(path, &r)) return 1;
    bool scored = false;
    bool fly = false;
    for (const Part& p : r.parts) {
        fly = fly || p.step == detect::Step::Fly;
        for (int n : p.expected) scored = scored || n >= 0;
    }
    for (unsigned i = 0; i < kSeats; ++i)
        if (setup.mode == detect::Mode::Tuned && r.on[i] && !fly && setup.peaks[i] == 0)
            fprintf(stderr, "seat %u: no \"fly\" note and no --peak: as in mode auto\n", i + 1);

    if (sweep) {
        if (!scored) {
            fprintf(stderr, "no note says how many passes to expect\n");
            return 1;
        }
        const double drops[] = {1, 2.5, 4, 5, 6, 8, 10, 12, 15};
        Setup manual = setup, learn = setup;
        manual.mode = detect::Mode::Manual;
        learn.mode = detect::Mode::Auto;
        setup.mode = detect::Mode::Tuned;
        float tops[kSeats];
        replay(r, learn, tops);
        auto cell = [&r](const Setup& s) {
            const Errors e = errors(r, replay(r, s));
            char text[24];
            snprintf(text, sizeof text, "%d+%d", e.missed, e.extra);
            printf("%8s", text);
        };
        printf("missed+extra passes\nunder the top   tuned   manual, with the pass end\n%18s", "");
        for (double d : drops) printf("%8.1f", d);
        printf(" dB\n");
        for (int s = 4; s <= 20; s += 2) {
            printf("%4d dB   ", s);
            setup.sens = (uint16_t)(s * kDb);
            cell(setup);
            for (unsigned i = 0; i < kSeats; ++i) manual.thresholds[i] = isnan(tops[i]) ? 0 : tops[i] - s * kDb;
            for (double d : drops) {
                manual.drop = (uint16_t)(d * kDb);
                cell(manual);
            }
            printf("\n");
        }
        return 0;
    }
    const std::vector<Found> found = replay(r, setup);
    printf("mode %s", detect::modeName(setup.mode));
    if (setup.mode == detect::Mode::Tuned) printf(", a pass is at most %.1f dB under the usual top", setup.sens / kDb);
    if (setup.mode == detect::Mode::Manual) printf(", a pass ends %.1f dB under the threshold", setup.drop / kDb);
    details(r, found);
    if (scored) {
        const Errors e = errors(r, found);
        printf("\nmissed %d extra %d\n", e.missed, e.extra);
    }
    return 0;
}
