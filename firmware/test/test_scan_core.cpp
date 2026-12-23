// PC tests for the scan core (src/scan_core.h), driven through a fake radio.
#include <math.h>
#include <stdio.h>

#include <vector>

#include "scan_core.h"

static int checks = 0, fails = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("  FAIL %s (%s:%d)\n", #c, __FILE__, __LINE__); \
        }                                                           \
    } while (0)

namespace {

struct FakeRadio : scan::RadioPort {
    std::vector<int> hops;       // retunes, in order
    std::vector<int> hopGains;   // the gain passed with each
    int tunedMhz = 0;
    bool failMeasure = false;
    float level = 0;
    float slotLevel[8] = {};
    bool useSlotLevel = false;
    uint32_t clock = 1000;
    bool live = true;
    int checked = 0;
    bool check() override {
        ++checked;
        return live;
    }
    void hop(int mhz, int g) override {
        hops.push_back(mhz);
        hopGains.push_back(g);
        tunedMhz = mhz;
    }
    bool measure(float* db, uint32_t* tUs) override {
        clock += 130;   // about one fast hop and dump
        *tUs = clock;
        if (failMeasure) return false;
        *db = level;
        if (useSlotLevel)
            for (int i = 0; i < 8; ++i)
                if (tunedMhz == 5658 + 37 * i) *db = slotLevel[i];
        return true;
    }
    int gainMax() override { return 89; }
};

struct Sample {
    unsigned slot;
    uint16_t rssi;
    uint32_t tUs;
};
std::vector<Sample> got;
void record(unsigned slot, uint16_t rssi, uint32_t tUs) { got.push_back({slot, rssi, tUs}); }

// The next round's time.
uint32_t due() {
    static uint32_t us = 0;
    return us += scan::kRoundUs;
}

const uint16_t kRaceband[8] = {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917};

}  // namespace

int main() {
    // ---- the RSSI scale ----
    CHECK(scan::Core::rssiFromDb(-10.0f) == 0);
    CHECK(scan::Core::rssiFromDb(53.75f) == 1023);
    CHECK(scan::Core::rssiFromDb(21.875f) == 512);   // 511.5 rounds up
    CHECK(scan::Core::rssiFromDb(-100.0f) == 0 && scan::Core::rssiFromDb(200.0f) == 1023);
    CHECK(scan::Core::rssiFromDb(NAN) == 0);

    // ---- a full list: slot order, values, timestamps ----
    {
        FakeRadio radio;
        scan::Core core(radio, scan::kDefaultGain, true);
        CHECK(core.state() == scan::State::Idle);
        core.cycle(due());
        CHECK(radio.hops.empty());   // no frequency, no scan
        radio.useSlotLevel = true;
        for (int i = 0; i < 8; ++i) radio.slotLevel[i] = -2.8f + 4 * i;
        got.clear();
        core.onSample = record;
        CHECK(core.setFrequencies(kRaceband));
        CHECK(core.state() == scan::State::Scan && core.mask() == 0xFF && core.frequency(7) == 5917);
        for (int i = 0; i < 100; ++i) core.cycle(due());
        CHECK(core.cycles == 100 && core.samples == 800 && core.failedDumps == 0);
        bool order = radio.hops.size() == 800, gains = true;
        for (size_t i = 0; order && i < radio.hops.size(); ++i) order = radio.hops[i] == 5658 + 37 * (int)(i % 8);
        for (int g : radio.hopGains) gains = gains && g == scan::kDefaultGain;
        CHECK(order && gains);
        bool slots = got.size() == 800, values = true, times = true;
        for (size_t i = 0; slots && i < got.size(); ++i) {
            slots = got[i].slot == i % 8;
            values = values && got[i].rssi == scan::Core::rssiFromDb(-2.8f + 4 * (int)(i % 8));
            times = times && got[i].tUs == 1000 + 130 * (uint32_t)(i + 1);
        }
        CHECK(slots && values && times);
    }

    // ---- the pace: a seat is read as often with one on as with six ----
    for (int seats : {1, 3, 6}) {
        FakeRadio radio;
        scan::Core core(radio, scan::kDefaultGain, true);
        uint16_t list[8] = {};
        for (int i = 0; i < seats; ++i) list[i] = kRaceband[i];
        core.setFrequencies(list);
        got.clear();
        core.onSample = record;
        radio.clock = 0xFFFF0000u;   // the clock wraps on the way
        for (const uint32_t from = radio.clock; radio.clock - from < 200000; radio.clock += 10) core.cycle(radio.clock);
        bool pace = got.size() >= 190u * seats && got.size() <= 200u * seats;
        for (size_t i = seats; i < got.size(); ++i) {
            const uint32_t gap = got[i].tUs - got[i - seats].tUs;
            pace = pace && gap >= scan::kRoundUs && gap <= scan::kRoundUs + 20;
        }
        CHECK(pace);
    }

    // ---- slots off, bad lists, all off ----
    {
        FakeRadio radio;
        scan::Core core(radio, scan::kDefaultGain, true);
        const uint16_t some[8] = {0, 5695, 0, 5769, 0, 0, 0, 0};
        CHECK(core.setFrequencies(some));
        CHECK(core.state() == scan::State::Scan && core.mask() == 0x0A);
        core.cycle(due());
        CHECK(radio.hops.size() == 2 && radio.hops[0] == 5695 && radio.hops[1] == 5769);
        // A frequency out of range rejects the whole list; the old one stays.
        const uint16_t low[8] = {5658, 5179, 0, 0, 0, 0, 0, 0};
        const uint16_t high[8] = {5658, 0, 0, 0, 0, 0, 0, 5918};
        CHECK(!core.setFrequencies(low) && !core.setFrequencies(high));
        CHECK(core.mask() == 0x0A && core.frequency(0) == 0 && core.frequency(1) == 5695);
        const uint16_t edges[8] = {5180, 0, 0, 0, 0, 0, 0, 5917};
        CHECK(core.setFrequencies(edges) && core.mask() == 0x81);
        const uint16_t none[8] = {};
        CHECK(core.setFrequencies(none) && core.state() == scan::State::Idle && core.mask() == 0);
        size_t hops = radio.hops.size();
        core.cycle(due());
        CHECK(radio.hops.size() == hops);
        CHECK(core.frequency(-1) == 0 && core.frequency(8) == 0);
    }

    // ---- a gain per slot ----
    {
        FakeRadio radio;
        scan::Core core(radio, scan::kDefaultGain, true);
        const uint16_t three[8] = {5658, 5695, 5732, 0, 0, 0, 0, 0};
        core.setFrequencies(three);
        core.setSlotGain(1, 20);
        core.setSlotGain(2, 90);   // above gainMax: the shared gain
        core.setSlotGain(8, 10);   // no such slot: ignored
        CHECK(core.slotGain(0) == 30 && core.slotGain(1) == 20 && core.slotGain(2) == 30 && core.slotGain(9) == 30);
        core.cycle(due());
        CHECK(radio.hopGains.size() == 3 && radio.hopGains[0] == 30 && radio.hopGains[1] == 20 &&
              radio.hopGains[2] == 30);
        core.setSlotGain(1, -1);
        CHECK(core.slotGain(1) == 30);
        // A new gain restarts that slot's filter: the old level does not
        // smear into readings at the new gain.
        radio.level = 0;
        for (int i = 0; i < 20; ++i) core.cycle(due());
        got.clear();
        core.onSample = record;
        radio.level = 40;
        core.setSlotGain(0, 50);
        core.cycle(due());
        CHECK(got.size() == 3 && got[0].rssi == scan::Core::rssiFromDb(40) && got[1].rssi < got[0].rssi);
    }

    // ---- failed dumps: no samples; a long run stops the scan ----
    {
        FakeRadio radio;
        scan::Core core(radio, scan::kDefaultGain, true);
        got.clear();
        core.onSample = record;
        const uint16_t two[8] = {5658, 5695, 0, 0, 0, 0, 0, 0};
        core.setFrequencies(two);
        for (int i = 0; i < 20; ++i) core.cycle(due());
        CHECK(got.size() == 40);   // every capture, not a decimated view
        radio.failMeasure = true;
        core.cycle(due());
        CHECK(got.size() == 40 && core.failedDumps == 2 && core.state() == scan::State::Scan);
        uint32_t now = 0xFFFFFF00u;   // the clock wraps on the way
        for (int i = 0; i < 100 && core.state() == scan::State::Scan; ++i) core.cycle(now += scan::kRoundUs);
        core.cycle(now);
        CHECK(core.state() == scan::State::ErrRf && core.failedDumps == (uint32_t)scan::kFailsForErrRf);
        size_t hops = radio.hops.size();
        core.cycle(now);
        CHECK(radio.hops.size() == hops && radio.checked == 0);   // stopped
        core.cycle(now += scan::kRecheckUs - 1);
        CHECK(radio.checked == 0);
        // Still dead: checked again every kRecheckUs.
        radio.live = false;
        core.cycle(now += 1);
        core.cycle(now += 1000);
        CHECK(radio.checked == 1 && core.state() == scan::State::ErrRf);
        // A new list does not end the fault, but has the radio checked at once.
        CHECK(core.setFrequencies(two) && core.state() == scan::State::ErrRf);
        core.cycle(now += 1000);
        CHECK(radio.checked == 2 && core.state() == scan::State::ErrRf && radio.hops.size() == hops);
        // Back: the scan goes on by itself, without a new list.
        radio.live = true;
        radio.failMeasure = false;
        core.cycle(now += scan::kRecheckUs);
        CHECK(radio.checked == 3 && core.state() == scan::State::Scan && got.size() == 42);
        // The next fault waits its time again before the first check.
        radio.failMeasure = true;
        for (int i = 0; i < 30; ++i) core.cycle(now += 1000);
        CHECK(core.state() == scan::State::ErrRf && radio.checked == 3);
    }

    // ---- a radio that failed at boot: a fault until a check finds it live ----
    {
        FakeRadio radio;
        radio.live = false;
        scan::Core core(radio, scan::kDefaultGain, false);
        CHECK(core.state() == scan::State::ErrRf);
        core.setFrequencies(kRaceband);   // the seats are loaded: no recovery
        CHECK(core.state() == scan::State::ErrRf);
        core.cycle(1000);
        CHECK(core.state() == scan::State::ErrRf && radio.checked == 1 && radio.hops.empty());
        radio.live = true;
        core.recheck(1000 + scan::kRecheckUs);   // at rest, without a cycle
        CHECK(core.state() == scan::State::Scan && core.mask() == 0xFF);
        // Without a seat on, the fault ends in Idle.
        scan::Core idle(radio, scan::kDefaultGain, false);
        idle.recheck(0);
        idle.recheck(scan::kRecheckUs);
        CHECK(idle.state() == scan::State::Idle);
    }

    // ---- a retuned slot starts its filter again, the others go on ----
    {
        FakeRadio radio;
        scan::Core core(radio, scan::kDefaultGain, true);
        uint16_t two[8] = {5658, 5695, 0, 0, 0, 0, 0, 0};
        core.setFrequencies(two);
        for (int i = 0; i < 20; ++i) core.cycle(due());
        got.clear();
        core.onSample = record;
        radio.level = 40;
        two[1] = 5732;
        core.setFrequencies(two);
        core.cycle(due());
        CHECK(got.size() == 2 && got[0].rssi < got[1].rssi && got[1].rssi == scan::Core::rssiFromDb(40));
    }

    // ---- probe: one raw reading of an enabled slot, no filter, no sample ----
    {
        FakeRadio radio;
        scan::Core core(radio, scan::kDefaultGain, true);
        core.onSample = record;
        got.clear();
        uint16_t r = 0;
        CHECK(!core.probe(0, &r));   // idle: no list yet
        const uint16_t one[8] = {0, 5800, 0, 0, 0, 0, 0, 0};
        core.setFrequencies(one);
        CHECK(!core.probe(0, &r));   // slot off
        CHECK(!core.probe(8, &r) && !core.probe(-1, &r));
        radio.level = 20;
        CHECK(core.probe(1, &r) && r == scan::Core::rssiFromDb(20));   // unfiltered
        CHECK(radio.tunedMhz == 5800 && got.empty());
        radio.failMeasure = true;
        uint32_t failed = core.failedDumps;
        CHECK(!core.probe(1, &r) && core.failedDumps == failed + 1);
    }

    // ---- measureAt: any frequency, also with no slot on, and the seats untouched ----
    {
        FakeRadio radio;
        scan::Core core(radio, scan::kDefaultGain, true);
        core.onSample = record;
        got.clear();
        float db = 0;
        radio.level = 12;
        CHECK(core.measureAt(5665, &db) && db == 12 && radio.tunedMhz == 5665 && got.empty());
        CHECK(!core.measureAt(5925, &db) && !core.measureAt(5100, &db) && radio.hops.size() == 1);
        const uint16_t one[8] = {0, 5800, 0, 0, 0, 0, 0, 0};
        core.setFrequencies(one);
        core.cycle(due());
        CHECK(core.measureAt(5665, &db) && got.size() == 1);
        core.cycle(due());
        CHECK(radio.tunedMhz == 5800 && got.size() == 2 && got[1].rssi == got[0].rssi);
        // Its failures do not stop the scan; a scan that has stopped is left alone.
        radio.failMeasure = true;
        for (int i = 0; i < 2 * scan::kFailsForErrRf; ++i) CHECK(!core.measureAt(5665, &db));
        CHECK(core.state() == scan::State::Scan);
        for (int i = 0; i < scan::kFailsForErrRf; ++i) core.cycle(due());
        const size_t hops = radio.hops.size();
        CHECK(core.state() == scan::State::ErrRf && !core.measureAt(5665, &db) && radio.hops.size() == hops);
    }

    printf("scan core: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
