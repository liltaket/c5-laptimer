// LapRF over TCP, like the ImmersionRC LapRF 8-Way's Ethernet port: one
// client at a time on port 5403, served by its own task. The timer and the
// gate base station (basestation/station) both run it.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace laprftcp {
constexpr int kPort = 5403;   // ImmersionRC LapRF 8-Way
// Starts the server task at this FreeRTOS priority.
void begin(int priority);
// LapRF core output, from the core's task: queues the whole packet or
// returns false (no client, or it is not keeping up). Never waits.
bool write(const uint8_t* data, size_t size);
// Called from the core's task: hands received bytes to the LapRF core there.
void drain(void (*feed)(uint8_t byte));
// Whether a client is connected, and how many have connected since start
// (a new one: a new number). Any task.
bool clientConnected();
uint32_t connectionCount();
// Passings kept that no client's socket has taken yet, 0 before begin(). Room
// is for Outbox::kPassings: one more drops a connected client, or with none
// connected the oldest passing. Any task.
unsigned passingsWaiting();
uint32_t passingsExpired();   // given up: no client took them in time, or too many waited
size_t describe(char* out, size_t cap);
}  // namespace laprftcp
