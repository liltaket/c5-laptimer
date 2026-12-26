// The base station's Wi-Fi radio has two uses: it sends to the pilots' goggles,
// and it listens to their radios (radio_ear.h). When it is on, and in which
// order: the listening begins after the radio has started and ends before it
// stops, as each asks something of the radio. The simulator comes before both,
// on the same band; the goggles' texts go out as before while it listens.
// No Arduino here: test/test_radio_ear.cpp.
#pragma once

// Often. goggles: a pilot has some. ear: listening is not turned off by hand.
// Radio: turn(bool), and on(), whether it is; Ear: turn(bool).
template <typename Radio, typename Ear>
void followRadio(bool goggles, bool simulator, bool ear, Radio& radio, Ear& listener) {
    const bool want = goggles && !simulator;
    if (!want || !ear) listener.turn(false);
    radio.turn(want);
    if (want && ear) listener.turn(radio.on());   // not on: it did not start
}
