// The SAM-M10Q's binary UBX protocol: frames, the configuration the timer
// sends it (UBX-CFG-VALSET), its replies (UBX-ACK), and the start-up sequence
// that finds its baud rate and configures it. gps.cpp moves the bytes.
//
// Section numbers: u-blox M10 SPG 5.10 interface description, UBX-21035062.
// No ESP-IDF here: test/test_gps.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "hw_json.h"

namespace ubx {

constexpr uint8_t kSync1 = 0xb5, kSync2 = 0x62;
constexpr uint8_t kClassAck = 0x05, kIdNak = 0x00, kIdAck = 0x01;
constexpr uint8_t kClassCfg = 0x06, kIdValset = 0x8a;
constexpr uint8_t kClassRxm = 0x02, kIdPmreq = 0x41;

// The 8-bit Fletcher checksum over class, ID, length and payload (3.4).
void checksum(const uint8_t* data, size_t n, uint8_t* a, uint8_t* b);
// A whole frame (3.2) in out: its length, or 0 if it does not fit in cap.
size_t frame(uint8_t cls, uint8_t id, const uint8_t* payload, size_t n, uint8_t* out, size_t cap);

struct Item {
    uint32_t key;
    uint32_t value;
};
// UBX-CFG-VALSET version 0 to the RAM layer (3.10.5): each key, then its
// value in as many bytes as the key's bits 30..28 say (4.3). 0 if it does not
// fit in cap, or a key has an 8-byte or unknown size.
size_t valset(const Item* items, size_t count, uint8_t* out, size_t cap);

// The latest UBX-ACK-ACK or -NAK (3.9) from the receiver.
struct Acks {
    uint32_t count = 0;   // received so far
    uint8_t cls = 0, id = 0;   // the message it answers
    bool ack = false;     // false: NAK
};

// One UBX frame out of the receiver's byte stream, fed from after kSync1.
class Reader {
public:
    enum class Got : uint8_t { More, Frame, Bad };
    static constexpr size_t kMaxPayload = 64;   // the timer asks for nothing longer

    void start() { synced_ = false; }
    Got push(uint8_t c);
    uint8_t cls() const { return buf_[0]; }
    uint8_t id() const { return buf_[1]; }
    size_t length() const { return (size_t)buf_[2] | (size_t)buf_[3] << 8; }
    const uint8_t* payload() const { return buf_ + 4; }

private:
    bool synced_ = false;
    size_t n_ = 0;
    uint8_t buf_[4 + kMaxPayload + 2] = {};   // class, ID, length, payload, checksum
};

// The SAM-M10Q starts at 9600 baud (integration manual UBX-22020019, 3.2.1),
// too slow for its default NMEA with four satellite systems. It drops what
// does not fit, and the GSV it sends last each second were lost. 38400
// carries the trimmed set (roughly 1.3 KB/s with four systems) with room.
constexpr uint32_t kFactoryBaud = 9600;
constexpr uint32_t kBaud = 38400;

// Finds the receiver at kBaud (it kept power while the timer restarted) or
// kFactoryBaud, moves it to kBaud, then sends the configuration and waits for
// each acknowledgement. Starts over when the NMEA stops (the receiver lost
// power). The timer's peripheral task calls step() every poll.
//
// sleep() puts a receiver that hears the timer into software standby
// (UBX-RXM-PMREQ, 3.15.6: about 0.05 mA instead of 12; SAM-M10Q data sheet),
// woken by its RXD. wake() sends it a few bytes to wake it, and it is found
// and set up as after power-up (whether it kept its settings or not).
class Setup {
public:
    static constexpr int64_t kListenUs = 2000000;   // NMEA comes once a second
    static constexpr int64_t kSwitchUs = 150000;    // the receiver needs ~100 ms for a new rate (3.2.1)
    static constexpr int64_t kAckUs = 1500000;      // ACK within a second (3.9)
    static constexpr int64_t kLostUs = 5000000;     // no NMEA this long: start over
    static constexpr int kTries = 3;                // each configuration message
    static constexpr int kBaudTries = 2;            // then it is not listening (its RXD)
    static constexpr size_t kMaxFrame = 96;         // out: the longest message is 77 bytes
    static constexpr int64_t kWakeUs = 500000;      // from the wake bytes to listening for NMEA
    static constexpr size_t kWakeBytes = 8;

    struct Step {
        uint32_t baud = 0;   // first set the UART to this rate (0: keep)
        size_t len = 0;      // then send this many bytes of out, and let them go out
    };
    // sentences: valid NMEA sentences so far (nmea::Receiver); acks: its UBX-ACKs.
    Step step(int64_t nowUs, uint32_t sentences, const Acks& acks, uint8_t* out, size_t cap);
    // Taken at the next step(). Asleep only from Done with the receiver
    // hearing the timer (Ok or Rejected); otherwise sleep() waits until then.
    void sleep() { sleepWanted_ = true; }
    void wake() { sleepWanted_ = false; }
    hw::GpsSetup result() const { return result_; }
    uint32_t baud() const { return baud_; }

private:
    enum class State : uint8_t { Start, Fast, Slow, Switch, Wait, Done, Asleep, Waking };
    Step enter(State s, int64_t nowUs, uint32_t sentences, uint32_t baud);
    Step send(int64_t nowUs, const Acks& acks, uint8_t* out, size_t cap);

    State state_ = State::Start;
    hw::GpsSetup result_ = hw::GpsSetup::Pending;
    uint32_t baud_ = 0, sentences_ = 0, acksAt_ = 0;
    int64_t sinceUs_ = 0;
    int message_ = 0, tries_ = 0, baudTries_ = 0;
    bool rejected_ = false;
    bool sleepWanted_ = false;
    bool wokeOnce_ = false;
};

}  // namespace ubx
