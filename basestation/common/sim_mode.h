// When the base station is a game controller for a flight simulator (GET and
// POST /api/sim), without Arduino: what a request asks for and what stands
// against it, the first time's way over a restart, and the answer.
// station/src/sim_usb.cpp does the rest, common/sim_pad.h is the controller.
//
// The controller is part of the USB device only for pilots who fly
// simulators: the first on=1 stores that, which takes a restart, as the
// computer must see another device. From then on it is always there, at
// rest until the mode is on, and the mode comes and goes without a restart.
// controller=0 takes it away again, with another.
//
// Whom to follow after that first restart waits in RAM that a restart
// keeps, for exactly that one: it is wiped as it is read, so any other
// start, also after a crash or without power, is one at normal work.
//
//   POST /api/sim   on=1&pilot=<id>[&rate=lora500]: follow the handset with
//                     that pilot's UID (/api/goggles keeps it). While the
//                     mode is on this changes the pilot.
//                   on=0: back to normal work
//                   reset=1: the numbers start again
//                   controller=0 or 1: without or with the controller
//   GET  /api/sim   ../README.md has the answer
//
// The UID is in no answer and no log. test/test_sim.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "goggles.h"
#include "sim_pad.h"

namespace sim {

struct Choice {
    char pilot[goggles::kIdLen + 1] = {};
    uint8_t rate = 0;   // its number in sync packets
};
// What waits in RAM for the next start.
struct Handover {
    uint32_t magic;
    Choice choice;
    uint32_t check;
};
void leave(Handover* ram, const Choice& c);
// True, and whom to follow, if leave() was the last to write it. Wipes it.
bool collect(Handover* ram, Choice* out);

// The rate the receiver board can follow.
inline constexpr const elrs::Rate& kBoardRate = elrs::kLora500;

struct Request {
    enum What : uint8_t { On, Off, Reset, Controller } what = Off;
    Choice choice;      // On
    bool keep = false;  // Controller
};
// Null, or what is wrong with the form.
const char* readRequest(const char* form, const goggles::Settings& pilots, Request* out);

// Whether the receiver board can follow a handset, by its kInfo.
bool canFollow(const char* info);

// Why the base station cannot leave its normal work now, or null.
struct Normal {
    const char* race = nullptr;     // base::Link::raceHold()
    bool roundOn = false;           // base::Link::roundOn(): also a start on its way
    bool timerUpdate = false;       // the timer's firmware update
    bool ownUpdate = false;         // its own: coming in, waiting or on trial
};
const char* against(const Normal& n);
const char* against(const Normal& n, const char* board);   // and why the board (its kInfo) cannot follow

// What the timer's and the race's API answers while the mode is on.
constexpr char kAnswerWhileOn[] =
    "{\"ok\":false,\"sim\":true,\"error\":\"the base station is a simulator's game controller now and has no link to "
    "the timer: turn that off first\"}";

constexpr uint32_t kSilentMs = 1500;    // no status from the receiver board for so long: it does not answer

struct View {
    bool on = false;
    bool controller = false;         // the USB device has it
    bool restarting = false;
    const char* refused = nullptr;   // why the restart did not happen after all
    const char* board = "";          // its kInfo
    // while it is on
    Choice choice;
    bool usb = false;                // a computer has the controller
    bool answers = false;            // a status within kSilentMs
    bool taken = false;              // it follows our pilot
    bool counted = false;            // and its counts are from our last order on
    Status status;
    uint32_t baud = 0, broken = 0;   // the UART's speed, and the frames that came in broken
    uint32_t firstUs = 0;            // from the request until the computer had the first sticks, 0 not yet
};
size_t describe(const View& v, const Pad& pad, char* out, size_t cap);

}  // namespace sim
