// C5 lap timer board: what the fork's Waveshare C5-Zero firmware lacks.
// Built only with C5MK_BOARD_C5LAPTIMER (platformio.ini).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_http_server.h"
#include "laprf_usb.h"

namespace c5lt {

// The fork's scan task (priority 10) never blocks while the LapRF endpoint
// owns the radio: it paces itself with busy waits. Board tasks must run above
// it or they never get the CPU. They sleep almost all the time.
constexpr int kTaskPriority = 12;

// First thing at boot: the 2.4 GHz amplifier off, the LoRa chip deselected.
// See docs/PORTING.md: the fork's link UART used these pins.
void safePins();
// SPI2 for the W5500, with the pad drive the board needs (test firmware).
void spiBus();

// Log messages (ESP_LOGx and printf) into a ring buffer for /log, as the
// board has no console when it runs on PoE.
void logBegin();
const char* resetReason();
bool safeMode();   // the previous start failed: network and web server only
// This run is fine (online for a while), or ends on purpose (an update, a
// planned restart): the next start is a normal one, not safe mode.
void markGood();
size_t logRead(size_t from, char* out, size_t cap);  // from the oldest byte
void logPanic(const char* text);   // from the panic handler only (crashlog.cpp)
size_t logText(char* out, size_t cap);

}  // namespace c5lt

namespace eth {
void begin();
bool online();
size_t describe(char* out, size_t cap);
}  // namespace eth

// The timer's network name: <name>.local over mDNS, and the DHCP hostname.
namespace netname {
constexpr size_t kMaxName = 32;
void begin();                 // before eth::begin: loads the name, starts the responder
void get(char* out);          // kMaxName + 1 bytes
// 1-32 of a-z, 0-9 and '-', not starting or ending with '-'. Upper case is
// lowered. Saved, and announced at once.
bool set(const char* name);
bool valid(const char* name);
void setAddress(uint32_t ipNetworkOrder);   // from eth: the current address
}  // namespace netname

namespace laprftcp {
constexpr int kPort = 5403;   // ImmersionRC LapRF 8-Way
void begin();
// LapRF core output, from the scan task: queues the whole packet or returns
// false (no client, or it is not keeping up). Never waits.
bool write(const uint8_t* data, size_t size);
// Called from the scan task: hands received bytes to the LapRF core there.
void drain(void (*feed)(uint8_t byte));
size_t describe(char* out, size_t cap);
}  // namespace laprftcp

namespace gps {
void begin();
size_t describe(char* out, size_t cap);
}  // namespace gps

namespace leds {
constexpr int kPilots = 8;
struct Settings {
    uint8_t brightness = 60;     // percent of the board's cap
    uint8_t idle[3] = {0, 0, 255};
    uint8_t pilot[kPilots][3] = {};
    uint16_t flashMs = 400;
    bool beep = false;
};
void begin();
void pass(uint8_t slot0Based);   // from the scan task: never blocks
void test();
void setRadioFault(bool fault);
Settings get();
bool set(const Settings& s, bool persist);
}  // namespace leds

namespace webui {
void begin(httpd_handle_t server);   // registers / and /api/...
// Scan task only:
void publish(const laprf::Core& core, uint64_t nowUs);
void drain(laprf::Core& core, uint64_t nowUs);
void pass(uint8_t slot0Based, uint64_t peakMonoUs, uint16_t peak);
}  // namespace webui

namespace power {
void begin();
float poeVolts();
size_t describe(char* out, size_t cap);
}  // namespace power
