// The race the timer runs itself (rules in race_logic.h): rounds staged by
// its page (webui.cpp) or a base station over LoRa (lora.cpp), ended by the
// timer, kept in RAM for the session. Also whether a LapRF client (LiveTime,
// here or through a base station) runs a race: the timer's own rounds wait
// for that one. Any task.
#pragma once

#include <stdint.h>

#include "race_logic.h"

namespace race {

bool begin();   // before lora::begin() and the web server: reads the saved format
// Stages the next round delayMs from now, or after the format's random
// delay if delayMs < 0: the start signal (LEDs) comes at that time, from a
// timer, not at the next poll. A final is first to finalLaps laps. Null on
// success, else why not (a fixed text, safe in JSON).
const char* start(int32_t delayMs, bool final = false, uint8_t finalLaps = 0);
// Ends the round now (or calls off a staged one) and stops auto-start. With
// startMs only the round that starts then: false, and nothing done, if
// another one is staged or runs.
bool stop(const uint32_t* startMs = nullptr);
// Forgets the session's rounds; false while one is staged or runs.
bool clear();
// False if out of range or a round is staged or runs. Saved by poll(),
// never while a round runs.
bool setFormat(const racelogic::Format& f);
racelogic::Format format();
// A guest has the timer: the format it sets is not saved, and with false the
// owner's holds again, after the round if one is staged or runs. An auto-start
// under way ends either way. The same twice does nothing.
void guest(bool on);
// A pass from the LapRF core, at its time on the timer's clock.
void pass(uint8_t seat, uint64_t atUs);
// The seats with passes held back from the round that runs (Session::hold).
void hold(uint8_t seats);
// From the peripheral task, about every 100 ms: ends rounds on time,
// auto-starts the next, saves a changed format.
void poll();
// A LapRF client's race state (0 stopped, 1-2 running): one connected
// here, which the LapRF core forgets once the client has been gone a while
// (laprf::kRaceForgetMs), and one at a base station (gate link), forgotten by
// poll() after gate::kLapRFRaceForgetMs without word (a lost stop, a base
// station gone). While it runs, a round of the timer's own ends at the next
// poll().
// lapRFRace() is either's.
void setLapRFRace(uint8_t state);
void setLinkLapRFRace(uint8_t state);
uint8_t lapRFRace();
// A LapRF client's race, or a session with a round staged, running or
// auto-started next: the timer stays awake and takes no update.
bool active();

// Why this is no time to stall the scan or change how passes are found: a
// round is staged or runs, or a LapRF client's race does. Null if none does.
const char* underWay();

// As gate::Race (staged, running, else stopped) and the current round's
// start in milliseconds since boot (0 before one).
void snapshot(uint8_t* state, uint32_t* startMs);
struct View {
    racelogic::State state;
    racelogic::Format format;
    racelogic::Round rounds[racelogic::kRounds];   // the oldest first
    unsigned count;
    uint32_t nextMs;    // auto-start: when the next round is staged, else 0
    uint32_t changes;   // counts changes to all of the above
    uint8_t id;         // the session's number: a new one after clear()
};
void view(View& out);
// The first round held that began after the one at afterMs (null: the first
// of all), once it has begun. For the laps on flash (lap_log.cpp).
bool roundAfter(const uint32_t* afterMs, racelogic::Round* out);
// The round that began at startMs, once it has ended.
bool roundEnded(uint32_t startMs, racelogic::Round* out);

}  // namespace race
