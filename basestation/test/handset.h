// A handset's transmitter, slot by slot (docs/elrs-air-facts.md): which
// packet it sends when. test_elrs.cpp holds it against the vectors.
#pragma once

#include <stdint.h>
#include <string.h>

#include "elrs_air.h"

static uint32_t seed = 1;
static uint32_t rnd() {   // xorshift: the same run each time
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed;
}

struct Tx {
    const elrs::Rate* rate;
    uint8_t uid[6];
    elrs::Keys keys;
    uint8_t hops[elrs::kHops];
    double atUs = 0;            // the slot's start, on the receiver's clock
    double ppm = 0;
    uint8_t counter = 0, ratio = 1, mode = 0, says = 0, saysMode = 0;
    unsigned hop = 0;
    bool syncs = true, on = true, data = false;   // data: this packet is one
    unsigned regular = 0;       // sync packets sent, which decide the slot of the next
    double syncedUs = -1e9;
    unsigned extra = 0;         // sync packets to come on any channel
    unsigned starts = 0;        // and after a start, on the sync channel
    bool changes = false;       // starts again after the last extra one
    double pauseUs = 12000;     // of a start
    unsigned away = 0;          // slots with nothing sent while both counters go on
    unsigned stands = 0, stood = 0;   // the same, but the hop position stands still, and the slot counter after a second

    Tx(const elrs::Rate& r, uint8_t last = 0xBC) : rate(&r), uid{0x12, 0x34, 0x56, 0x78, 0x9A, last}, says(r.number) {
        keys = elrs::keysOf(uid);
        elrs::hopOrder(keys.syncWord, hops);
    }
    void setUid(const uint8_t* to) {
        memcpy(uid, to, sizeof uid);
        keys = elrs::keysOf(uid);
        elrs::hopOrder(keys.syncWord, hops);
    }
    bool sends() const { return on && !away && !stands && !silent(); }
    bool silent() const { return ratio && counter % (256u >> ratio) == 0; }
    unsigned slotOfHop() const { return counter % rate->slotsPerHop; }
    bool extraSync() const { return !silent() && (slotOfHop() == 1 || slotOfHop() == 2) && (extra || (starts && hop % 80 == 0)); }
    bool regularSync() const {
        return syncs && !silent() && hop % 80 == 0 && atUs - syncedUs > 3000 && slotOfHop() >= regular / 2 % rate->slotsPerHop;
    }
    bool sync() const { return sends() && !data && (extraSync() || regularSync()); }
    void announce(uint8_t rateNumber, uint8_t switchMode) {
        says = rateNumber, saysMode = switchMode, extra = 3, changes = true;
    }
    void packet(uint8_t p[8]) const {
        memset(p, 0, 8);
        if (sync()) {
            const uint8_t s[7] = {elrs::kSyncPacket, (uint8_t)hop, counter, says, (uint8_t)(ratio << 1 | saysMode), uid[4], uid[5]};
            memcpy(p, s, 7);
        } else {
            for (int i = 1; i < 7; ++i) p[i] = (uint8_t)rnd();
            p[0] = data ? elrs::kDataPacket : elrs::kStickPacket;
        }
        check(p);
    }
    void check(uint8_t p[8]) const {
        uint16_t c = elrs::checkOf(p, keys.checkStart, counter);
        p[0] |= (uint8_t)(c >> 8 << 2);
        p[7] = (uint8_t)c;
    }
    void next() {
        bool last = false;
        if (sync()) {
            if (extraSync()) {
                if (extra) last = --extra == 0 && changes;
                else --starts;
            } else {
                ++regular;
            }
            syncedUs = atUs;
        }
        data = false;
        atUs += rate->slotUs * (1 + ppm / 1e6);
        if (stands) {
            --stands;
            if (++stood <= 1000000u / rate->slotUs) ++counter;
            return;
        }
        stood = 0;
        if (away) --away;
        if (slotOfHop() + 1 == rate->slotsPerHop) hop = (hop + 1) % elrs::kHops;
        ++counter;
        if (!last) return;
        changes = false;
        starts = 10;
        if (says == rate->number && saysMode == mode) {   // something else: it goes on in step
            away = 6;
            return;
        }
        atUs += pauseUs;
        counter = 1, hop = 0, mode = saysMode;
        if (says != rate->number) on = false;
    }
    void place(unsigned h, uint8_t c) { hop = h, counter = c; }
};
