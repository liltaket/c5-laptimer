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

    // The network silent as it was once: a frame half written, 657 given up in
    // the next two minutes, the computer's frames still coming.
    {
        usbStuck::Silence s;
        uint32_t now = 33600, givenUp = 0, heard = 11700, at = 0;
        CHECK(!s.check(now, 9596, givenUp, heard));
        while (now < 60000 && !at) {
            now += 20;
            if (now % 200 == 0) ++givenUp;
            if (now % 500 == 0) ++heard;
            if (s.check(now, 9596, givenUp, heard)) at = now;
        }
        CHECK(at && at - 33600 >= usbStuck::kSilentMs && at - 33600 < 5000);
    }
    // Not when one gets out now and then, however slowly; nor when the
    // computer sleeps (it sends nothing), nor when nobody asks for anything.
    for (int how = 0; how < 3; ++how) {
        usbStuck::Silence s;
        uint32_t sent = 1000, givenUp = 0, heard = 1000;
        bool silent = false;
        for (uint32_t now = 1000; now < 600000; now += 20) {
            if (now % 100 == 0) givenUp += how != 2;
            if (now % 100 == 0) heard += how != 1;
            if (how == 0 && now % 2500 == 0) ++sent;
            silent |= s.check(now, sent, givenUp, heard);
        }
        CHECK(!silent);
    }
    // A computer that never takes a frame: a restart would not help.
    {
        usbStuck::Silence s;
        bool silent = false;
        for (uint32_t now = 1000; now < 60000; now += 20) silent |= s.check(now, 9, now / 100, now / 100);
        CHECK(!silent);
    }

    printf("test_usb_stuck: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
