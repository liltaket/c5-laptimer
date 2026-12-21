// Rest and deep sleep as they run (src/rest.cpp), with the hardware replaced
// by idf/ and the stand-ins below.
#include <stdio.h>

#include "c5lt.h"
#include "driver/gpio.h"
#include "esp_sleep.h"
#include "gps.h"
#include "leds.h"
#include "lora.h"
#include "power.h"
#include "radio.h"
#include "rest.h"
#include "rest_logic.h"
#include "saving.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static constexpr int64_t kS = 1000000, kMin = 60 * kS, kHour = 60 * kMin;

static bool cable = false, scanning = true;
static uint32_t polls = 0;
static int offCalls = 0, packetsServed = 0;

namespace power {
void snapshot(hw::Power& p) { p = hw::Power(), p.source = hw::Source::Battery; }
bool batteryOnly() { return true; }
bool turnOff() { return ++offCalls > 0; }
bool holdForNap(int) { return true; }
void endNap() {}
}  // namespace power
namespace eth {
bool online() { return cable; }
void setSlowLooks(bool) {}
bool phyPowered() { return false; }
}  // namespace eth
namespace lora {
void snapshot(hw::Lora& l) { l = hw::Lora(), l.gatePolls = polls; }
bool holdForNap(int) { return true; }
void endNap() {   // the LoRa task reads the packet, which lowers DIO1
    if (idf::pin.level) ++packetsServed, ++polls;
    idf::pin.level = false;
}
}  // namespace lora
namespace gps {
void setAsleep(bool) {}
}  // namespace gps
namespace leds {
void setLights(Lights) {}
}  // namespace leds
namespace radio {
void sleep() {}
void wake() {}
void stop() { scanning = false; }
bool start() { return scanning = true; }
}  // namespace radio
namespace saving {
hw::SavingSettings get() { return hw::SavingSettings(); }
}  // namespace saving

struct Radio : scan::RadioPort {
    bool check() override { return true; }
    void hop(int, int) override {}
    bool measure(float* db, uint32_t* us) override { return *db = 0, *us = 0, true; }
    int gainMax() override { return 89; }
};
struct Port : laprf::Port {
    bool write(const uint8_t*, size_t) override { return true; }
    void frequencies(const uint16_t*) override {}
};
static Radio radioPort;
static Port port;
static scan::Core scanCore(radioPort, 40, true);
static laprf::Core core(port);

static void runUntil(int64_t us) {
    while (idf::nowUs < us) {
        if (rest::step(idf::nowUs, false)) rest::look(scanCore, core);
        else idf::nowUs += 100000;
    }
}

int main() {
    // Three hours over a cable, with no base station ever: the hour before
    // deep sleep starts with the rest, 15 minutes after the cable is out.
    cable = true;
    runUntil(3 * kHour);
    cable = false;
    const int64_t out = idf::nowUs;
    runUntil(out + 15 * kMin + kHour - 10 * kS);
    CHECK(scanning);
    runUntil(out + 15 * kMin + kHour + 10 * kS);
    CHECK(!scanning);

    // A LoRa packet in a nap: served, with no interrupt that never ends, the
    // pin back as lora.cpp set it up, and the timer back at rest.
    idf::packetUs = idf::nowUs + 25 * kS;
    runUntil(idf::nowUs + 40 * kS);
    CHECK(packetsServed == 1);
    CHECK(idf::pin.storms == 0);
    CHECK(idf::pin.interrupt && idf::pin.type == GPIO_INTR_POSEDGE && !idf::pin.wakeup);
    CHECK(scanning);

    // Deep again an hour after that poll. Six hours later it turns off, and
    // asks again for as long as it still runs.
    runUntil(idf::nowUs + kHour + 10 * kS);
    CHECK(!scanning);
    runUntil(idf::nowUs + rest::kOffUs - kMin);
    CHECK(offCalls == 0);
    runUntil(idf::nowUs + kMin + 30 * kS);
    CHECK(offCalls == 1);
    runUntil(idf::nowUs + 10 * kMin);
    CHECK(offCalls >= 9 && offCalls <= 11);

    printf("rest, as it runs: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
