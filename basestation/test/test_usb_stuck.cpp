// Stuck IN endpoints of the S3's USB controller (common/usb_stuck.cpp), with
// register values read from the base station while they were stuck.
#include <stdio.h>

#include "usb_stuck.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using usbStuck::InEndpoint;
using usbStuck::State;

int main() {
    // The serial port's data endpoint: 64 bytes to write, empty FIFO, no interrupt.
    const InEndpoint noRefill = {0x81098040, 0x00080040, 32, 32, false};
    CHECK(usbStuck::classify(noRefill) == State::NoRefill);
    InEndpoint refilling = noRefill;
    refilling.refillOn = true;
    CHECK(usbStuck::classify(refilling) == State::Ok);
    // Disabled: nothing to send, whatever the size register says.
    InEndpoint idle = noRefill;
    idle.ctl = 0x01098040;
    CHECK(usbStuck::classify(idle) == State::Ok);

    // The network's data endpoint: all written, 6 packets unsent, FIFO empty.
    const InEndpoint lost = {0x80488040, 0x00300000, 32, 32, false};
    CHECK(usbStuck::classify(lost) == State::Lost);
    // Packets still in the FIFO: they go out when the computer asks.
    InEndpoint queued = lost;
    queued.fifoFree = 16;
    CHECK(usbStuck::classify(queued) == State::Ok);
    // Done: no packets left.
    InEndpoint done = lost;
    done.tsiz = 0;
    CHECK(usbStuck::classify(done) == State::Ok);

    // Lost only when seen twice with the same registers.
    usbStuck::Watch w;
    CHECK(w.check(lost) == State::Ok);
    CHECK(w.check(lost) == State::Lost);
    CHECK(w.check(done) == State::Ok);
    CHECK(w.check(lost) == State::Ok);
    // A packet went out in between: still moving.
    InEndpoint fewer = lost;
    fewer.tsiz = 0x00280000;   // 5 packets
    CHECK(w.check(fewer) == State::Ok);
    CHECK(w.check(lost) == State::Ok);
    CHECK(w.check(done) == State::Ok);
    CHECK(w.check(lost) == State::Ok);
    // NoRefill needs no second look.
    usbStuck::Watch w2;
    CHECK(w2.check(noRefill) == State::NoRefill);

    printf("test_usb_stuck: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
