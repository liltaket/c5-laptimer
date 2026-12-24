// The base station's LapRF bridge with a scoring program at its other end, for
// the PC tests that need both.
#pragma once

#include <string.h>

#include <vector>

#include "laprf_bridge.h"
#include "laprf_outbox.h"
#include "laprf_usb.h"
#include "link_air.h"

// The bridge with the LapRF core and the socket's queue, as laprf_gate.cpp
// joins them, and the scoring program's end of the connection.
struct Bridge {
    struct Port : laprf::Port {
        laprftcp::Outbox box;
        uint64_t us = 0;
        bool write(const uint8_t* data, size_t size) override { return box.push(data, size, us); }
        void frequencies(const uint16_t*) override {}
    } port;
    laprf::Core core{port};
    bridge::PassFeed feed;
    uint32_t startMs;
    bool connected = false, reads = true;
    int drops = 0;
    std::vector<uint8_t> in;   // what the program got
    explicit Bridge(uint32_t nowMs) : startMs(nowMs) {
        tick(nowMs);
        core.begin(port.us, true, 0, 3200, true);
    }
    void tick(uint32_t nowMs) { port.us = 3600ull * 1000000 + (uint64_t)(nowMs - startMs) * 1000; }
    void open(uint32_t nowMs) {
        port.box.open(port.us);
        connected = true;
        feed.connected(nowMs);
    }
    void close() {
        port.box.close();
        connected = false;
    }
    bridge::Mark mark() const { return feed.mark(port.box.stats().pending); }   // as kept over a restart
    void setClock(uint64_t epochMs) {
        uint8_t p[10] = {2, 8}, f[64];
        memcpy(p + 2, &epochMs, 8);
        core.injectFrame(f, laprf::encodeFrame(0xDA0C, p, sizeof p, f, sizeof f, true), port.us);
    }
    void step(Air& a) {
        tick(a.now);
        if (!connected) feed.disconnected();
        feed.feed(a.link, a.now, core.timeSet(), [&](uint8_t seat, uint32_t age, uint16_t peak) {
            if (port.box.stats().pending >= bridge::kPassingsAhead) return false;
            if (core.reportPass(seat, port.us - (uint64_t)age * 1000, peak)) feed.queued();
            return true;
        });
        if (!connected) return port.box.expire(port.us);
        if (a.now % 5) return;
        auto send = [](void* c, const uint8_t* d, size_t n) {
            Bridge* b = (Bridge*)c;
            if (!b->reads) return 0;
            b->in.insert(b->in.end(), d, d + n);
            return (int)n;
        };
        auto r = port.box.pump(send, this);
        if (r == laprftcp::Outbox::Result::Overflow || r == laprftcp::Outbox::Result::Failed) ++drops, close();
    }
    void run(Air& a, uint32_t ms) {
        for (uint32_t i = 0; i < ms; ++i) a.run(1), step(a);
    }
    struct Got {
        uint8_t seat = 0;
        uint64_t us = 0;
        uint16_t peak = 0;
    };
    std::vector<Got> passes() const {
        std::vector<Got> out;
        std::vector<uint8_t> f;
        bool escape = false;
        for (uint8_t b : in) {
            if (b == 0x5A) f.clear();
            else if (b == 0x5C) escape = true;
            else if (b != 0x5B) f.push_back(escape ? (uint8_t)(b - 0x40) : b), escape = false;
            else if (f.size() > 6 && (f[4] | f[5] << 8) == 0xDA09) {
                Got g;
                for (size_t i = 6; i + 1 < f.size(); i += 2u + f[i + 1]) {
                    if (f[i] == 1) g.seat = f[i + 2];
                    if (f[i] == 2) memcpy(&g.us, &f[i + 2], 8);
                    if (f[i] == 0x22) memcpy(&g.peak, &f[i + 2], 2);
                }
                out.push_back(g);
            }
        }
        return out;
    }
};
