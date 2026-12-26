// The C5 lap timer board's modules: the interfaces main.cpp, timing.cpp and
// the web pages use.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "detect.h"
#include "esp_http_server.h"
#include "laprf_usb.h"
#include "mdns.h"

namespace c5lt {

// ---- Task priorities (one CPU core) ----
//
// The scan (the main task, main.cpp, lend.cpp) never blocks: it retunes and dumps back
// to back, so a task below it runs only when the scan steps aside. It does
// that between two cycles, once per kScanSliceUs: it drops to kLendPriority,
// so whatever is ready above that runs at once, and an esp_timer puts it
// back after kLendUs at the latest. With nothing ready below it the scan
// carries straight on. Web and status work so costs the scan at most kLendUs
// in every kScanSliceUs (about 9%), and nothing while there is none. With
// the web server above the scan, three browsers polling at 4 Hz slowed the
// scan by about 18% (measured on the board).
//
// Above the scan, never starved:
// - ESP-IDF's own tasks: Wi-Fi (23), esp_timer (22), events (20), lwIP's
//   tcpip (18) and the W5500 receive task (15), which empties the chip's
//   receive buffer on its interrupt, so frames keep coming in whatever the
//   scan does. Their work follows the network traffic; the web pages' share
//   of it is paced by the web server, which only runs when the scan lends.
// - kLaprfPriority: the LapRF TCP task. It only moves LapRF traffic, which
//   the protocol keeps small, and waits in select() in between.
// Below the scan:
// - kTaskPriority: board tasks that sleep almost all the time (the
//   peripheral task with GPS and the battery guard, the LoRa task, the LEDs,
//   the Ethernet watch). Above the web tasks, so a busy page cannot hold
//   them off for longer than one lend. Only the LoRa reply to a base station
//   cannot wait for the lends: lora.cpp lifts its task above the scan for
//   the few milliseconds it takes.
// - kWebPriority: the web server and the mDNS responder.
constexpr int kScanPriority = 10;
constexpr int kLaprfPriority = kScanPriority + 1;
constexpr int kTaskPriority = 6;
constexpr int kWebPriority = 5;
constexpr int kLendPriority = 1;   // above only the idle task
constexpr int64_t kScanSliceUs = 10000;
constexpr int64_t kLendUs = 1000;
static_assert(kTaskPriority < kScanPriority && kWebPriority < kTaskPriority && kLendPriority < kWebPriority,
              "the scan lends the CPU to the board and web tasks");

// First thing at boot: the 2.4 GHz amplifier off, both SPI chips deselected.
// See docs/PORTING.md: the fork's link UART used these pins.
void safePins();
// SPI2 for the W5500, with the pad drive the board needs (test firmware).
void spiBus();

// Log messages (ESP_LOGx and printf) into a ring buffer for /log, as the
// board has no console when it runs on PoE.
void logBegin();
const char* resetReason();
// A random nonzero number for this start. Passes are numbered from 1 in each
// start; the page and a base station tell the starts apart by it.
uint16_t bootId();
bool safeMode();   // the starts before failed (boot_policy.h): network and web server only
// This run is fine (online for a while), or ends on purpose (an update, a
// planned restart): no start has failed any more, so the next is a normal one.
void markGood();
size_t logRead(size_t from, char* out, size_t cap);  // from the oldest byte
void logPanic(const char* text);   // from the panic handler only (crashlog.cpp)

}  // namespace c5lt

namespace eth {
void begin();
bool online();
// Ethernet or the web server did not start; it is tried again now and then.
bool failed();
// A new firmware is being uploaded over Ethernet.
bool updating();
size_t describe(char* out, size_t cap);
}  // namespace eth

// The timer's network name: <name>.local over mDNS, and the DHCP hostname.
namespace netname {
constexpr size_t kMaxName = mdns::kMaxName;
void begin();                 // before eth::begin: loads the name, starts the responder
void get(char* out);          // kMaxName + 1 bytes
// 1-32 of a-z, 0-9 and '-', not starting or ending with '-'. Upper case is
// lowered. Saved, and announced at once.
bool set(const char* name);
bool valid(const char* name);
void setAddress(uint32_t ipNetworkOrder);   // from eth: the current address
}  // namespace netname

namespace gps {
void begin();
size_t describe(char* out, size_t cap);
}  // namespace gps

namespace leds {
constexpr int kPilots = 8;
struct Settings {
    uint8_t brightness = 100;    // percent of the board's cap
    uint8_t idle[3] = {0, 0, 255};
    // By channel, 1 to 8: red, orange, yellow, green, teal, blue, violet, pink.
    // The web page's LAMPS has the same list.
    uint8_t pilot[kPilots][3] = {{255, 0, 0}, {255, 80, 0}, {255, 176, 0}, {0, 255, 0},
                                 {0, 255, 160}, {0, 80, 255}, {110, 0, 255}, {255, 0, 120}};
    uint16_t flashMs = 400;
    bool beep = false;
};
// First thing at start, in every mode: the LEDs dark. Until the data pin is
// driven they may have latched any colour while the board powered up.
void dark();
// The stored settings, for get() and set(): safe mode too, where begin() is
// not called, or a change there would store the defaults over the others.
void load();
void begin();
void pass(uint8_t slot0Based);   // from the scan task: never blocks
void test();
void setRadioFault(bool fault);
Settings get();
bool set(const Settings& s, bool persist);
}  // namespace leds

namespace webui {
// Before any task that uses what follows, and whatever becomes of Ethernet:
// settings also come over the gate link.
void begin();
void addHandlers(httpd_handle_t server);   // registers / and /api/...
// Scan task only:
void publish(const laprf::Core& core, const detect::Detector& detector, uint64_t nowUs);
// True if it handed over a setting or command.
bool drain(laprf::Core& core, detect::Detector& detector, uint64_t nowUs);
void pass(uint8_t slot0Based, uint64_t peakMonoUs, uint16_t peak);
// Any task. The seats as the scan task last published them; false before it
// has. *current is false while a setting queued since then is not in them
// yet.
bool seatSnapshot(laprf::SeatInfo out[laprf::kSeats], bool* current);
// Pass detection as last published, the same way; the mode with the changes
// queued since then, so that a calibration can follow its mode at once.
detect::Mode detectMode();
bool detectSnapshot(detect::Common* common, detect::SeatView (&views)[laprf::kSeats], bool* current);
// A pass finder change for the scan task; false if it cannot be queued now.
bool queueChange(const detect::Change& c);
// Any task. A seat change and then a save, queued for the scan task as the
// page's POST /api/cmd cmd=slot is (seat 0-7, gain -1 unchanged); false if
// the queue stayed full.
bool queueSlot(unsigned seat0Based, bool on, uint16_t mhz, uint16_t threshold, int gain);
// timing::guest() for the seats and the pass finder, in turn with the changes
// queued before and after it; false if the queue stayed full.
bool queueGuest(bool on);
}  // namespace webui

namespace power {
void begin();
float poeVolts();
size_t describe(char* out, size_t cap);
}  // namespace power
