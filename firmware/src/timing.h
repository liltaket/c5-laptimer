// The timing chain, all in the scan task: scan core (scan_core.h) -> LapRF
// core (laprf_usb.h) -> LapRF over TCP (laprf_tcp.cpp), the web GUI and the
// LEDs. LiveTime and the web GUI configure the seats through the LapRF core,
// which retunes the scan.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "channel_finder.h"
#include "scan_core.h"
#include "who_flies.h"

namespace timing {

// After the radio is up (radioOk false: it is not).
void begin(scan::RadioPort& radio, bool radioOk);
// One scan cycle, then LapRF input, the web GUI and LapRF timers.
void step();
// A race staged or running: from a LapRF client, or one a base station or
// the page started (race.cpp). Any task.
bool raceRunning();
// The 5.8 GHz receiver failed its check: no pass is found until it is back
// (checked again every few seconds). False before begin(). Any task.
bool receiverStopped();
// RSSI samples taken since boot, all seats (for /api/hw).
uint32_t sampleCount();
// The scan's state for the web GUI: true while it is scanning.
bool scanning();
// Its name ("scanning", "RADIO FAULT", "idle (no frequency)", or "starting"
// before the scan exists). A fixed text: safe in JSON.
const char* scanStateName();
// Starts (over) or ends the search for a drone's channel (channel_finder.h).
// It ends by itself when a race starts. Any task.
void findChannel(bool on);
// How it goes, any task: searching at once after findChannel(true).
find::View channelFound();
// Listens for who flies (who_flies.h) until it is told not to, but while a
// race runs; at rest only for whether somebody does. Any task.
void listen(bool on);
who::View whoFlies();
// A guest uses the timer (true) while its owner is away: seats, race format
// and pass detection work as ever, but only the owner's are saved. With false
// all of the owner's hold again, and the search for a channel and the listening
// are as it left them. Passes held back until now come up to a few seconds
// later. From the LoRa task only, not in a round. The same twice does nothing;
// false if the scan task was busy, and nothing is done: ask again.
bool guest(bool on);
// For the status page.
size_t describe(char* out, size_t cap);

}  // namespace timing
