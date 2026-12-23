// The base station's end of the talk with the receiver board while the pilot
// flies a simulator (sim_frame.h): the order whom to follow until the board
// has taken it, and the faster UART. It only makes the talk quicker: a board
// that does not answer at the faster speed is talked to at modem::kBaud, and
// so is one whose frames come in broken. station/src/sim_usb.cpp has the
// UART. No Arduino here: test/test_sim.cpp.
#pragma once

#include "sim_frame.h"

namespace sim {

constexpr uint32_t kEchoMs = 60;            // a board asked for another speed answers within this: it may start its radio first
constexpr uint32_t kSpeedAgainMs = 100;     // kSpeed sent again to keep it
constexpr uint32_t kSilentMostMs = 500;     // nothing from the board for so long: all from the start
constexpr uint32_t kOrderAgainMs = 100;     // the order not taken
constexpr unsigned kSpeedTries = 8;         // asked for in vain
constexpr unsigned kBrokenMost = 10;        // more broken frames than this
constexpr uint32_t kBrokenWithinMs = 1000;  // within this: not faster than modem::kBaud any more
static_assert(3 * kSpeedAgainMs <= kSpeedKeptMs, "two of them may get lost");
static_assert(kSpeedTries * kEchoMs > kSpeedKeptMs + kSpeedAgainMs, "a board still at the faster speed hears the last ones");
static_assert(kSilentMostMs > 2 * kStatusEveryMs, "one status may get lost");

class Talk {
public:
    struct Line {
        virtual void write(const uint8_t* frame, size_t n) = 0;
        // Both ways, once all that was written is out.
        virtual void speed(uint32_t baud) = 0;
    };
    explicit Talk(Line& line) : line_(line) {}

    // The line is at modem::kBaud.
    void begin(const Follow& order, uint32_t ms);
    void order(const Follow& order, uint32_t ms);
    // The board is the modem again with these settings (modem_frame.h), and
    // the line at modem::kBaud.
    void end(const modem::Radio& radio);
    void tick(uint32_t ms);
    // Every good frame, and how many broken ones there have been.
    void heard(uint8_t type, const uint8_t* data, size_t n, uint32_t ms);
    void broken(uint32_t total, uint32_t ms);

    bool taken() const { return taken_; }   // the last order, by a status
    uint32_t baud() const { return baud_; }

private:
    void send(uint8_t type, const uint8_t* data, size_t n);
    void sendOrder(uint32_t ms);
    void sendSpeed(uint32_t baud);
    void change(uint32_t baud);
    void slow(uint32_t ms);

    Line& line_;
    Follow order_;
    bool taken_ = false, agreed_ = false;   // agreed_: the board answered at this speed
    uint32_t baud_ = modem::kBaud;
    uint32_t orderAtMs_ = 0, speedAtMs_ = 0, heardAtMs_ = 0;
    unsigned tries_ = 0;
    uint32_t broken_ = 0, brokenAtMs_ = 0;
};

}  // namespace sim
