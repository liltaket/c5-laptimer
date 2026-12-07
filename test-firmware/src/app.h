// The test modules and the shared result table.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace app {

// One LED per entry, in this order (docs: README "What the LEDs mean").
enum Test { kChip, kCharger, kPower, kLeds, kBuzzer, kGps, kPps, kEth, kLoraRx, kLoraTx, kRf, kVtx, kLap, kTestCount };

enum class Status : uint8_t { NotRun, Running, Pass, Warn, Fail };

void report(Test test, Status status, const char* fmt = "", ...) __attribute__((format(printf, 3, 4)));
// The whole table as text; returns the length.
constexpr size_t kReportSize = 3200;
size_t reportText(char* out, size_t cap);
void showResultsOnLeds();

// Console. key() returns -1 if nothing was typed.
int key();
bool readLine(char* out, size_t cap);   // blocks until Enter
bool askYesNo(const char* question);
void sleepMs(uint32_t ms);

}  // namespace app

namespace leds {
void begin();
void set(int index, uint8_t r, uint8_t g, uint8_t b);
void fill(uint8_t r, uint8_t g, uint8_t b);
void show();
}  // namespace leds

namespace buzzer {
void begin();
void beep(int hz, int ms);
}  // namespace buzzer

namespace power {
void begin();          // charger limits and the background battery guard
void testCharger();
void testPower();
float poeVolts();
}  // namespace power

namespace gps {
void begin();
void testUart();
void testPps(int seconds);
}  // namespace gps

namespace eth {
void begin();          // SPI Ethernet, DHCP, the status page and firmware upload
void test();
}  // namespace eth

namespace ota {
void addHandlers(void* server);   // GET and POST /update on the web server
void confirm();                    // keep a newly uploaded image: it reached the network
size_t describe(char* out, size_t cap);
}  // namespace ota

namespace lora {
void begin();          // front end off, radio reset to idle
void testReceive();
void testTransmit(int dbm, int packets);   // the caller has asked for the antenna
void listen(int seconds);
}  // namespace lora

namespace rf {
void test();
void vtx(int mhz, int seconds);                       // mhz 0: all Raceband channels
void lap(int mhz, int seconds, int threshold);        // threshold 0: from the noise floor
}  // namespace rf
