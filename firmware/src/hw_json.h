// The board's peripherals as one snapshot, and its JSON for GET /api/hw
// (hwapi.cpp). Each module fills its part (power, gps, lora); the formatter
// writes the reply in parts, so the HTTP handler can send it in chunks from a
// small buffer. A value the board does not know is null in the JSON.
//
// No ESP-IDF here: test/test_hw.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace hw {

template <typename T>
struct Opt {
    bool known = false;
    T value = T();
    void set(T v) {
        known = true;
        value = v;
    }
};

enum class Charge : uint8_t { Unknown, None, Pre, Fast, Done };
enum class Source : uint8_t { Unknown, Poe, Usb, Battery };

// How the battery is charged, set from the page or the base station and
// saved (power_logic.h has the limits).
struct PowerSettings {
    bool charge = true;        // false: never charge
    uint16_t maxMa = 1024;     // fast charge current
    uint16_t fullMv = 4208;    // the voltage charging stops at
};

struct Power {
    Opt<int> poeMv, vbusMv, sysMv, batMv, batPct, chargeMa, faults;
    Opt<bool> battery;   // fitted; unknown on outside power when it may be full or missing
    Charge charge = Charge::Unknown;
    Source source = Source::Unknown;
    bool low = false;   // on battery and under the warning level
    bool turningOff = false;   // asked to turn off: the battery is disconnected in 10-15 s
    Opt<float> tempC;    // the timer's own temperature (the chip's sensor)
    bool cold = false;   // charging held off because the timer is too cold
    bool hot = false;    // or too hot (power_logic.h: the limits)
    bool throttled = false;   // the charger lowers its current: its own chip is hot (THERM_STAT)
    Opt<float> tsPct;    // the charger's TS pin, % of REGN: its thermistor input
    PowerSettings settings;
};
// Power as one JSON object, the same in /api/hw, and in /api/state of the
// timer and the base station. Returns its length, 0 if it does not fit.
size_t formatPower(const Power& p, char* out, size_t cap);
// Its battery part only, as members without the braces. p null: each is null.
size_t formatBattery(const Power* p, char* out, size_t cap);

// The satellite systems the GPS reports in view, in the order of
// Gps::inViewBy and the JSON. GPS includes SBAS (both use its talker ID).
enum Gnss : uint8_t { kGps, kGalileo, kBeidou, kQzss, kGlonass, kGnssCount };
extern const char* const kGnssNames[kGnssCount];   // "gps", "gal", "bds", "qzss", "glo"

// How the GPS took the timer's configuration (gps_ubx.h, Setup).
enum class GpsSetup : uint8_t {
    Unknown,    // the GPS is not running
    Pending,    // finding its baud rate or configuring it
    Ok,         // the receiver acknowledged every message
    Rejected,   // it refused one (UBX-ACK-NAK)
    NoAnswer,   // it did not acknowledge, or kept its baud rate
    NoData,     // no NMEA at either baud rate
    Asleep,     // in software standby while the timer rests (rest.cpp)
};
const char* setupName(GpsSetup s);   // the JSON's names; nullptr for Unknown

struct Gps {
    bool fix = false;
    int sats = 0;          // used in the fix: GSA, or GGA (which stops at 12) without GSA
    Opt<int> inView;       // in view, all systems (GSV); unknown for a second without GSV
    Opt<int> inViewBy[kGnssCount];   // the same per system; unknown when it sent no GSV
    char utc[21] = {};   // "2026-12-19T20:11:55Z"; empty: unknown
    uint32_t pps = 0;
    Opt<uint32_t> ppsAgeMs, nmeaAgeMs;
    Opt<float> ppm;    // the timer clock against the time pulse; + is fast
    // Where the fix is (GGA), north and east positive; unknown without a fix.
    // Exposed in JSON rounded to 4 decimals (~11 m) only while fix is true.
    Opt<float> latDeg, lonDeg;
    uint32_t badSentences = 0;   // since the UART last changed rate: a link that drops bytes
    uint32_t baud = 0;           // the UART's rate; 0 while the GPS is not running
    GpsSetup setup = GpsSetup::Unknown;
};

// The GPS in short, for /api/state on the timer and over the gate link.
enum class GpsReceiver : uint8_t { Unknown, Ok, Setup, Silent };
constexpr uint32_t kGpsSilentMs = 3000;   // no NMEA for longer: silent
struct GpsBrief {
    bool fix = false;
    Opt<int> sats, inView;   // used in the fix, in view
    GpsReceiver receiver = GpsReceiver::Unknown;   // Unknown: the GPS is not running, or asleep
    Opt<float> latDeg, lonDeg;   // set on timer when fix & position are known (not sent over LoRa)
};
// Ok: NMEA within kGpsSilentMs, set up (or it refused a setting, which
// leaves it working). Setup: being set up, or nothing heard yet since the
// start. Silent: heard before but not for kGpsSilentMs, or never at either
// baud rate.
GpsBrief brief(const Gps& g);
// {"fix":,"sats":,"in_view":,"receiver":"ok"|"setup"|"silent"|null}; its
// length, 0 if it does not fit.
size_t formatGps(const GpsBrief& g, char* out, size_t cap);

struct Lora {
    bool present = false;      // the chip answered
    const char* state = "off";   // off, rx, tx, error
    int freqMhz = 0;
    Opt<float> noiseDbm, lastRssiDbm, lastSnrDb;
    uint32_t rxPackets = 0;
    uint32_t badPackets = 0;   // heard with a bad CRC or header
    uint32_t gatePolls = 0;    // base station polls answered (gate_link.h)
    bool txEnabled = false;    // this build allows the transmit test
    const char* error = nullptr;
};

struct Eth {
    Opt<int> speed;   // Mbit/s, while the link is up
    char ip[16] = {};
    char name[33] = {};
    bool direct = false;
    int linkDrops = 0;
};

struct Sys {
    uint32_t upS = 0, heap = 0, heapMin = 0, heapDmaLargest = 0;
    char fw[33] = {};
    char built[34] = {};
    char image[9] = {};    // first 8 hex digits of the image's ELF SHA-256: unique per build
    char slot[17] = {};
    const char* reset = nullptr;
    Opt<uint32_t> scanPerS;
};

// Power saving on battery (saving.cpp; rules: rest_logic.h, eth_power.h).
struct SavingSettings {
    bool rest = true;          // rest when nothing happens
    uint16_t restMin = 15;     // after this many minutes of nothing
    uint8_t looksPerS = 4;     // looks at the seats while resting
    bool ethOff = true;        // Ethernet transceiver down with no cable
    bool gpsSleep = true;      // GPS in standby on battery, but now and then for the time
};

// {"rest":,"rest_min":,"looks_per_s":,"eth_off":,"gps_sleep":}, the same in
// /api/hw and in the base station's /api/state; its length, 0 if it does not
// fit.
size_t formatSaving(const SavingSettings& v, char* out, size_t cap);

struct Snapshot {
    Power power;
    Gps gps;
    Lora lora;
    Eth eth;
    Sys sys;
    SavingSettings saving;
};

// The reply is kParts parts in order; part 0 opens the object, the last
// closes it. Returns the part's length, or 0 if it does not fit in cap (no
// part is ever sent cut short) or part is out of range. kPartCap always fits.
constexpr int kParts = 6;
constexpr size_t kPartCap = 416;
size_t formatPart(const Snapshot& s, int part, char* out, size_t cap);

enum class Test : uint8_t { Invalid, Buzzer, Leds, LoraTx };
// The body of POST /api/hw/test: {"what":"buzzer"|"leds"|"lora_tx"}.
Test parseTest(const char* body, size_t size);

}  // namespace hw
