// A plain threshold pass finder for the LapRF core's protocol tests: a pass
// starts above the seat's threshold, ends kDrop below it, and is timed at the
// middle of its highest readings. The timer's real finder (detect.h) has its
// own tests (test_detect.cpp); this one keeps the protocol tests about the
// protocol.
#pragma once

#include "laprf_usb.h"

struct ThresholdFinder : laprf::PassFinder {
    static constexpr float kDrop = 160;
    struct Seat {
        bool crossing = false, armed = true;
        uint16_t peak = 0;
        uint64_t firstUs = 0, lastUs = 0;
    } seats[laprf::kSeats];
    unsigned retunes = 0;

    bool sample(unsigned seat, uint16_t wire, uint64_t tUs, float threshold, Pass* out) override {
        Seat& s = seats[seat];
        const float exit = threshold - kDrop;
        if (s.crossing) {
            if (wire > s.peak) {
                s.peak = wire;
                s.firstUs = s.lastUs = tUs;
            } else if (wire == s.peak) {
                s.lastUs = tUs;
            }
            if (wire > exit) return false;
            s.crossing = false;
            s.armed = true;
            out->peakUs = s.firstUs + (s.lastUs - s.firstUs) / 2;
            out->peak = s.peak;
            return true;
        }
        if (wire <= exit) {
            s.armed = true;
            return false;
        }
        if (wire <= threshold) return false;
        if (s.armed) {
            s.crossing = true;
            s.peak = wire;
            s.firstUs = s.lastUs = tUs;
        }
        s.armed = false;
        return false;
    }
    void stop(unsigned seat, bool armed) override {
        seats[seat].crossing = false;
        seats[seat].armed = armed;
    }
    void retuned(unsigned) override { ++retunes; }
    float enter(unsigned, float threshold) const override { return threshold; }
};

// A LapRF core that finds passes with a ThresholdFinder.
struct TestCore : laprf::Core {
    ThresholdFinder finder;
    explicit TestCore(laprf::Port& port) : laprf::Core(port) { setFinder(&finder); }
};
