// When the base station is a game controller for a flight simulator (GET and
// POST /api/sim), without Arduino: what a request asks for, the first time's
// way over a restart, and the answer. What stands against it: gate_api.h.
// station/src/sim_usb.cpp does the rest, common/sim_pad.h is the controller.
//
// The controller is part of the USB device only for pilots who fly
// simulators: the first on=1 stores that, which takes a restart, as the
// computer must see another device. From then on it is always there, at
// rest until the mode is on, and the mode comes and goes without a restart.
// controller=0 takes it away again, with another.
//
// Once on, the mode stays on until somebody ends it or the power is cut: whom
// it follows stands in RAM that a restart keeps, for that first restart and
// for any that nobody asked for, after a crash or to repair USB. Only when
// those come one upon the other is it given up, for normal work.
//
//   POST /api/sim   on=1&pilot=<id>[&rate=lora500]: follow the handset with
//                     that pilot's UID (/api/goggles keeps it). While the
//                     mode is on this changes the pilot.
//                   on=0: back to normal work
//                   reset=1: the numbers start again
//                   controller=0 or 1: without or with the controller
//                 Over USB only, else 403, as POST /api/pair
//   GET  /api/sim   ../README.md has the answer
//
// The UID is in no answer and no log. test/test_sim.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <type_traits>

#include "goggles.h"
#include "sim_pad.h"

namespace sim {

struct Choice {
    char pilot[goggles::kIdLen + 1];
    uint8_t rate;   // its number in sync packets
};
// What stands in RAM while the mode is on, or is to be after a restart.
struct Kept {
    uint32_t magic;
    Choice choice;
    uint8_t planned;   // the next restart is ours
    uint8_t inARow;    // unplanned ones without kSteadyMs between them
    uint16_t back;     // all of them since the mode was turned on
    uint32_t check;
};
static_assert(std::is_trivially_default_constructible_v<Kept>, "a constructor would run at each start, and clear what was kept over it");
constexpr uint32_t kSteadyMs = 60000;
constexpr uint8_t kInARowMost = 3;
void keep(Kept* ram, const Choice& c, bool restarts);   // the mode is turned on, or its pilot changed
void forget(Kept* ram);                                 // it is ended
void steady(Kept* ram);                                 // it has been on for kSteadyMs
uint16_t timesBack(const Kept& ram);
// At a start, once. GivenUp: too many in a row, and nothing is kept any more.
enum class Start : uint8_t { Normal, Planned, Back, GivenUp };
Start atStart(Kept* ram, bool powerCut, Choice* out);

// The rate the receiver board can follow.
inline constexpr const elrs::Rate& kBoardRate = elrs::kLora500;

struct Request {
    enum What : uint8_t { On, Off, Reset, Controller } what = Off;
    Choice choice{};    // On
    bool keep = false;  // Controller
};
// Null, or what is wrong with the form.
const char* readRequest(const char* form, const goggles::Settings& pilots, Request* out);

// Whether the receiver board can follow a handset, by its kInfo.
bool canFollow(const char* info);

// Why the board (its kInfo) cannot follow, or null. What the base station
// itself does that is in the way: base::Gate::simAgainst().
const char* boardAgainst(const char* info);

constexpr uint32_t kSilentMs = 1500;    // no status from the receiver board for so long: it does not answer

struct View {
    bool on = false;
    bool controller = false;         // the USB device has it
    bool restarting = false;
    const char* refused = nullptr;   // why the restart did not happen after all
    const char* board = "";          // its kInfo
    // while it is on
    Choice choice{};
    uint16_t back = 0;               // so often it came back after a restart that nobody asked for
    bool usb = false;                // a computer has the controller
    bool answers = false;            // a status within kSilentMs
    bool taken = false;              // it follows our pilot
    bool counted = false;            // and its counts are from our last order on
    Status status;
    uint32_t baud = 0, broken = 0;   // the UART's speed, and the frames that came in broken
    uint32_t firstUs = 0;            // from the request until the computer had the first sticks, 0 not yet
};
size_t describe(const View& v, const Pad* pad, char* out, size_t cap);

}  // namespace sim
