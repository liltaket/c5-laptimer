// When the base station is a game controller for a flight simulator instead
// (GET and POST /api/sim), without Arduino: the mode's way over a restart,
// what a request asks for and what stands against it, and the answer.
// station/src/sim_usb.cpp does the rest, common/sim_pad.h is the controller.
//
// The computer sees another USB device in this mode, so it starts with a
// restart. Whom to follow waits in RAM that a restart keeps, for exactly
// that one: it is wiped as it is read, so any other start, also after a
// crash or without power, gives the normal base station. Nothing is saved.
//
//   POST /api/sim   on=1&pilot=<id>[&rate=lora500]: follow the handset with
//                     that pilot's UID (/api/goggles keeps it). While the
//                     mode is on this changes the pilot, with no restart.
//                   on=0: the normal base station again, by a restart
//                   reset=1: the numbers start again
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
    enum What : uint8_t { On, Off, Reset } what = Off;
    Choice choice;   // On
};
// Null, or what is wrong with the form.
const char* readRequest(const char* form, const goggles::Settings& pilots, Request* out);

// What the receiver board runs, by its kInfo.
enum class Board : uint8_t { Unknown, Sim, Modem, Other };
Board boardOf(const char* info);

// Why the base station cannot leave its normal work now, or null.
struct Normal {
    const char* race = nullptr;     // base::Link::raceHold()
    bool roundOn = false;           // base::Link::roundOn(): also a start on its way
    bool timerUpdate = false;       // the timer's firmware update
    bool ownUpdate = false;         // its own: coming in, waiting or on trial
    Board board = Board::Unknown;
};
const char* against(const Normal& n);

// What the timer's and the race's API answers while the mode is on.
constexpr char kAnswerWhileOn[] =
    "{\"ok\":false,\"sim\":true,\"error\":\"the base station is a simulator's game controller now and has no link to "
    "the timer: turn that off first\"}";

constexpr uint32_t kSilentMs = 1500;    // no status from the receiver board for so long: it does not answer
constexpr uint32_t kHoldingMs = 100;    // the last sticks are older than this: they stand still

struct View {
    bool on = false;
    bool restarting = false;
    const char* refused = nullptr;   // why the last change of the mode did not happen after all
    const char* board = "";          // its kInfo
    // while it is on
    Choice choice;
    bool usb = false;                // a computer has the controller
    bool answers = false;            // a status within kSilentMs
    bool taken = false;              // it follows our pilot
    bool counted = false;            // and its counts are from our last order on
    Status status;
    uint32_t nowUs = 0;
};
size_t describe(const View& v, const Pad& pad, char* out, size_t cap);

}  // namespace sim
