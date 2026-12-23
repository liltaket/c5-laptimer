// The board's SX1280 as a receiver of ExpressLRS's LoRa at 500 Hz, and
// nothing else: there is no way to transmit in here. Commands straight over
// SPI, as few for each packet as the data sheet (rev 3.2) allows, so that a
// packet is up at the base station and the next channel is on in time.
//
// Receive single mode (11.6.5): a packet ends in STDBY_RC, where the channel
// may be changed at once, and lies at the buffer's start (8.2), so neither
// has to be asked for. It is also what erratum 16.1 asks for in busy air.
//
// No wait here is longer than kBusyMs for each command: a radio that does
// not answer is dead() from then on, and commands do nothing until begin().
#pragma once

#include <stdint.h>

class Sx1280Rx {
public:
    // The pins and SPI. Leaves the radio in reset.
    void pins();
    // Resets the radio and sets it up, not listening yet. False if it does
    // not answer. Takes a few ms, 25 at most.
    bool begin(bool invertIq);
    void off();   // back into reset
    // Reset, and its pin let go: the radio and that pin as after power-on.
    void release();
    bool dead() const { return dead_; }

    // The packet last received. From DIO1 rising until listen().
    void read(uint8_t out[8]);
    // Ends a reception that has not brought a packet.
    void standby();
    // Listens for one packet, from standby.
    void listen(uint8_t channel);
    uint8_t channel() const { return channel_; }

private:
    static constexpr uint32_t kBusyMs = 2, kStartMs = 15;
    bool ready(uint32_t ms);
    // out: n bytes to send, overwritten by what comes back. n: up to 12.
    void transfer(uint32_t* words, unsigned n);
    template <class... B>
    void command(B... bytes);
    uint8_t readRegister(uint16_t address);

    bool dead_ = true;
    uint8_t channel_ = 0xFF;   // the frequency set, 0xFF none
};
