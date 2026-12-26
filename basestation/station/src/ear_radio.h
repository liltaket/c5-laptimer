// Listens to pilots' radios (common/radio_ear.h) with the base station's own
// Wi-Fi radio, and counts what they say of their channel (common/ear_news.h).
// It sends nothing. What it hears is addressed to others, but the chip answers
// for the address that the interface has: while goggle_radio.cpp sends, that is
// a pilot's, and it may answer that pilot's radio then. Whether it answers for
// others while it listens, and whether "answered" for the goggles is still
// right, is not in ESP-IDF's guides. To be measured: test/made_up_radios.
//
// The Wi-Fi radio itself is goggle_radio.cpp's, on the channel this needs.
// When it listens: common/radio_turns.h.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "base_link.h"
#include "goggles.h"

namespace earRadio {

// On only while the Wi-Fi radio is. One that did not start is not tried again
// until it has been turned off. Often from loop().
void turn(bool wanted);
// Whose radios are the pilots', and what the timer in use hears. Often, under the caller's lock.
void follow(const goggles::Settings& pilots, const base::Link& link, uint32_t nowMs);
// {"on","failed" (to start, or to stop),"now" (this clock), and the counts (common/ear_news.h)}.
// Returns the length, 0 if it does not fit.
size_t json(char* out, size_t cap);

}  // namespace earRadio
