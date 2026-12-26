// PC tests for the pass finder's JSON and commands (src/detect_json.h), and
// changes applied to the finder.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <initializer_list>

#include "detect.h"
#include "detect_json.h"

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

void json() {
    char out[detectjson::kPartCap];
    detect::Common common;
    detect::Settings s;
    size_t n = detectjson::settings(common, out, sizeof out);
    CHECK(n && !strcmp(out, "\"mode\":\"manual\",\"linked\":true,\"adapt\":true,\"sens\":512,\"drop\":160"));

    detect::SeatView v = {};
    v.set = s;
    v.enter = v.exit = v.heldTop = v.floor = v.peak = NAN;
    n = detectjson::seat(v, out, sizeof out);
    CHECK(n && !strcmp(out,
                       "{\"state\":null,\"held\":0,\"own\":false,\"adapt\":true,\"sens\":512,\"enter\":null,"
                       "\"exit\":null,\"held_top\":null,\"floor\":null,\"peak\":null,\"cal\":\"idle\",\"cal_at\":null}"));

    // The longest a seat can be fits kPartCap.
    v.own = true;
    v.state = detect::SeatState::Learning;
    v.held = 6;
    v.set.sens = 2560;
    v.enter = v.exit = v.heldTop = v.floor = v.peak = 4095.4f;
    v.cal = detect::Cal::Failed;
    v.hasCalAt = true;
    v.calAtUs = 0xFFFFFFFFFFFFFFFFull;
    n = detectjson::seat(v, out, sizeof out);
    CHECK(n > 0 && strstr(out, "{\"state\":\"learning\",\"held\":6,") && strstr(out, "\"enter\":4095,") && strstr(out, "\"cal\":\"failed\"") &&
          strstr(out, "\"cal_at\":18446744073709551}"));
    CHECK(detectjson::seat(v, out, 40) == 0);   // too small: nothing, never cut short
    CHECK(detectjson::settings(common, out, 20) == 0);
}

void forms() {
    detect::Change c;
    CHECK(!detectjson::changeFromForm("cmd=detect&sens=900&adapt=0", &c));
    CHECK(c.seat == -1 && !c.calibrate && c.has == (detect::Change::kSens | detect::Change::kAdapt) && c.sens == 900 &&
          !c.adapt && !c.notInRace());
    CHECK(!detectjson::changeFromForm("cmd=detect&mode=auto", &c) && c.has == detect::Change::kMode &&
          c.mode == detect::Mode::Auto && c.seat == -1 && c.notInRace());
    CHECK(!strcmp(detectjson::changeFromForm("cmd=detect&mode=best", &c), "mode is manual, auto or tuned"));
    CHECK(!detectjson::changeFromForm("cmd=detect&seat=3&own=1&sens=320&peak=2900", &c));
    CHECK(c.seat == 3 && c.own && c.sens == 320 && c.peak == 2900 &&
          c.has == (detect::Change::kOwn | detect::Change::kSens | detect::Change::kPeak));
    CHECK(!detectjson::changeFromForm("cmd=detect&linked=1", &c) && c.has == detect::Change::kLinked && c.linked);

    CHECK(!strcmp(detectjson::changeFromForm("cmd=detect&sens=63", &c), "sens must be 64-2560"));
    CHECK(!strcmp(detectjson::changeFromForm("cmd=detect&drop=4000", &c), "drop must be 16-2048"));
    CHECK(!strcmp(detectjson::changeFromForm("cmd=detect&seat=3&drop=320", &c), "drop is for all seats"));
    CHECK(!strcmp(detectjson::changeFromForm("cmd=detect&seat=8&own=1", &c), "seat must be 0-7"));
    CHECK(!strcmp(detectjson::changeFromForm("cmd=detect&adapt=2", &c), "linked, own and adapt are 0 or 1"));
    CHECK(!strcmp(detectjson::changeFromForm("cmd=detect&peak=3000", &c), "own and peak need a seat"));
    CHECK(!strcmp(detectjson::changeFromForm("cmd=detect&seat=1&peak=5000", &c), "peak must be 0-4095"));
    CHECK(!strcmp(detectjson::changeFromForm("cmd=detect", &c), "nothing to change"));
    // What cannot be read is not left out: the rest would be done without it, or for every seat.
    for (const char* bad : {"seat=x&sens=900", "seat=&sens=900", "seat=00000000000000003&sens=900", "sens=9O0&adapt=0", "adapt=yes&sens=900",
                            "drop=1.5&sens=900", "seat=1&peak=&own=1", "mode=automatic&adapt=0"}) {
        c = {};
        CHECK(detectjson::changeFromForm(bad, &c) && !c.has);
    }

    CHECK(!detectjson::calibrationFromForm("cmd=calibrate&seat=all&step=fly", detect::Mode::Tuned, 0x05, &c));
    CHECK(c.calibrate && c.seats == 0x05 && c.step == detect::Step::Fly);
    CHECK(!detectjson::calibrationFromForm("cmd=calibrate&seat=2&step=fly", detect::Mode::Tuned, 0x05, &c) && c.seats == 0x04);
    CHECK(!strcmp(detectjson::calibrationFromForm("cmd=calibrate&seat=1&step=fly", detect::Mode::Tuned, 0x05, &c), "no such seat is on"));
    // Cancel reaches a seat that was turned off mid-step.
    CHECK(!detectjson::calibrationFromForm("cmd=calibrate&seat=1&step=cancel", detect::Mode::Tuned, 0x05, &c) && c.seats == 0x02);
    CHECK(!detectjson::calibrationFromForm("cmd=calibrate&seat=all&step=cancel", detect::Mode::Tuned, 0, &c) && c.seats == 0xFF);
    CHECK(!strcmp(detectjson::calibrationFromForm("cmd=calibrate&seat=x&step=fly", detect::Mode::Tuned, 0xFF, &c),
                  "seat must be 0-7 or all"));
    CHECK(!strcmp(detectjson::calibrationFromForm("cmd=calibrate&seat=1&step=floor", detect::Mode::Tuned, 0xFF, &c),
                  "step is fly or cancel"));
    CHECK(!strcmp(detectjson::calibrationFromForm("cmd=calibrate&step=fly", detect::Mode::Tuned, 0xFF, &c),
                  "need seat (0-7 or all) and step (fly or cancel)"));
    CHECK(!strcmp(detectjson::calibrationFromForm("cmd=calibrate&seat=1&step=fly", detect::Mode::Auto, 0xFF, &c),
                  "only in mode tuned"));
    CHECK(!detectjson::calibrationFromForm("cmd=calibrate&seat=1&step=cancel", detect::Mode::Auto, 0xFF, &c));
}

// Forms through to the finder, as the timer's scan task applies them.
void applied() {
    detect::Detector d;
    d.begin();
    detect::Change c;
    CHECK(!detectjson::changeFromForm("cmd=detect&mode=tuned", &c) && d.apply(c, 0) && d.mode() == detect::Mode::Tuned);
    CHECK(!detectjson::changeFromForm("cmd=detect&drop=300", &c) && d.apply(c, 0) && d.common().drop == 300);
    // own=1 with a value: a copy of the shared set, then the value.
    CHECK(!detectjson::changeFromForm("cmd=detect&seat=4&own=1&sens=1024", &c) && d.apply(c, 0));
    CHECK(!d.linked() && d.view(4).own && d.settings(4).sens == 1024);
    CHECK(!detectjson::changeFromForm("cmd=detect&seat=4&peak=3000", &c) && d.apply(c, 0));
    auto enter = [&d] {
        static uint64_t us = 0;
        laprf::PassFinder::Pass p;
        d.sample(4, 500, us += 2000, 0, &p);
        return d.enter(4, 0);
    };
    CHECK(enter() == 3000 - 1024 && d.view(4).peak == 3000);
    CHECK(!detectjson::changeFromForm("cmd=detect&linked=1", &c) && d.apply(c, 0));
    CHECK(d.linked() && !d.view(4).own && enter() == 3000 - detect::kDefaultSens);
    CHECK(!detectjson::calibrationFromForm("cmd=calibrate&seat=all&step=fly", detect::Mode::Tuned, 0x11, &c) && d.apply(c, 5));
    CHECK(d.view(0).cal == detect::Cal::Fly && d.view(4).cal == detect::Cal::Fly && d.view(1).cal == detect::Cal::Idle);
    // A change the form never makes: refused, the rest applied.
    c = {};
    c.seat = 2;
    c.has = detect::Change::kSens | detect::Change::kOwn;
    c.own = true;
    c.sens = 9999;
    CHECK(!d.apply(c, 0) && d.view(2).own && d.settings(2).sens == detect::kDefaultSens);
}

}  // namespace

int main() {
    json();
    forms();
    applied();
    printf("test_detect_json: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
