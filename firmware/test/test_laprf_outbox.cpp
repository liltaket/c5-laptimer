// PC tests for the LapRF TCP output queue (laprf_outbox.cpp), fed by the real
// LapRF core the way node.cpp and laprf_tcp.cpp connect them on the board.
#include "laprf_outbox.h"

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include <vector>

#include "laprf_usb.h"
#include "threshold_finder.h"

namespace {

int checks = 0;
int failures = 0;
#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    } \
} while (0)

constexpr uint16_t kPassing = 0xDA09;
constexpr uint16_t kStatus = 0xDA0A;
using laprftcp::Outbox;

uint64_t clockUs = 0;

// The board's LaprfPort: every frame goes to the outbox (laprftcp::write).
struct Port : laprf::Port {
    Outbox* box;
    explicit Port(Outbox* b) : box(b) {}
    bool write(const uint8_t* data, size_t size) override { return box->push(data, size, clockUs); }
    void frequencies(const uint16_t*) override {}
};

// A socket that takes `budget` more bytes, then would block.
struct Socket {
    std::vector<uint8_t> got;
    long budget = LONG_MAX;
    bool fail = false;
};

int sendTo(void* context, const uint8_t* data, size_t size) {
    Socket* s = (Socket*)context;
    if (s->fail) return -1;
    size_t n = (long)size < s->budget ? size : (size_t)s->budget;
    s->budget -= (long)n;
    s->got.insert(s->got.end(), data, data + n);
    return (int)n;
}

struct Frame {
    uint16_t type;
    uint32_t passing;   // passing number, for passing records
};

// Splits a client's byte stream into frames; every one must be whole and
// have a good CRC.
bool frames(const std::vector<uint8_t>& stream, std::vector<Frame>* out) {
    out->clear();
    size_t i = 0;
    while (i < stream.size()) {
        if (stream[i] != 0x5A) return false;
        std::vector<uint8_t> raw{0x5A};
        size_t j = i + 1;
        for (; j < stream.size() && stream[j] != 0x5B; ++j) {
            if (stream[j] == 0x5A) return false;
            if (stream[j] == 0x5C) {
                if (++j >= stream.size()) return false;
                raw.push_back((uint8_t)(stream[j] - 0x40));
            } else {
                raw.push_back(stream[j]);
            }
        }
        if (j >= stream.size()) return false;   // cut short
        raw.push_back(0x5B);
        if (raw.size() < 8 || (size_t)(raw[1] | raw[2] << 8) != raw.size()) return false;
        uint16_t crc = (uint16_t)(raw[3] | raw[4] << 8);
        raw[3] = raw[4] = 0;
        if (laprf::crc16Arc(raw.data(), raw.size()) != crc) return false;
        Frame f = {(uint16_t)(raw[5] | raw[6] << 8), 0};
        for (size_t k = 7; k + 2 < raw.size();) {
            uint8_t tag = raw[k], len = raw[k + 1];
            if (tag == 0x21 && len == 4 && f.type == kPassing)
                f.passing = raw[k + 2] | raw[k + 3] << 8 | raw[k + 4] << 16 | (uint32_t)raw[k + 5] << 24;
            k += 2 + len;
        }
        out->push_back(f);
        i = j + 1;
    }
    return true;
}

std::vector<uint32_t> passings(const std::vector<Frame>& fs) {
    std::vector<uint32_t> out;
    for (const Frame& f : fs)
        if (f.type == kPassing) out.push_back(f.passing);
    return out;
}

// One pass on slot 1 (threshold 3200 wire units = 800 raw) starting at t.
void passAt(laprf::Core& core, uint64_t t) {
    clockUs = t;
    core.sample(0, 500, t);
    core.sample(0, 900, t + 10000);
    core.sample(0, 960, t + 30000);
    clockUs = t + 40000;
    core.sample(0, 500, t + 40000);
}

struct Rig {
    Outbox box;
    Port port{&box};
    TestCore core{port};
    Rig() { core.begin(0); }
};

void frameTypeTests() {
    // LiveTime mode also escapes XON/XOFF; the type is read through escapes.
    const uint8_t escaped[] = {0x5A, 0x5C, 0x51, 0x00, 0x5C, 0x53, 0x5C, 0x1A, 0x09, 0xDA, 0x5B};
    uint16_t type = 0;
    CHECK(laprftcp::frameType(escaped, sizeof escaped, &type) && type == kPassing);
    const uint8_t cut[] = {0x5A, 0x08, 0x00, 0x12, 0x34, 0x5C};
    CHECK(!laprftcp::frameType(cut, sizeof cut, &type));
    const uint8_t notFrame[] = {0x00, 0x08, 0x00, 0x12, 0x34, 0x09, 0xDA, 0x5B};
    CHECK(!laprftcp::frameType(notFrame, sizeof notFrame, &type));
}

void deliveryTests() {
    Rig r;
    // Nobody connected yet: frames and passings are refused, as before.
    passAt(r.core, 200000);
    CHECK(r.core.counters().writeDrops == 1);
    CHECK(r.box.stats().pending == 0);

    Socket s;
    r.box.open(clockUs);
    r.core.tick(1000000);   // status
    passAt(r.core, 1300000);
    r.core.tick(2000000);
    CHECK(r.box.pump(sendTo, &s) == Outbox::Result::Idle);
    std::vector<Frame> fs;
    CHECK(frames(s.got, &fs));
    CHECK(fs.size() == 3 && fs[0].type == kStatus && fs[1].type == kPassing && fs[2].type == kStatus);
    CHECK(fs.size() == 3 && fs[1].passing == 2);   // the first pass (number 1) was dropped

    // Bytes the socket would not take wait for the next pump.
    s.got.clear();
    s.budget = 5;
    r.core.tick(3000000);
    CHECK(r.box.pump(sendTo, &s) == Outbox::Result::Blocked);
    CHECK(r.box.pump(sendTo, &s) == Outbox::Result::Blocked);
    s.budget = LONG_MAX;
    CHECK(r.box.pump(sendTo, &s) == Outbox::Result::Idle);
    CHECK(frames(s.got, &fs) && fs.size() == 1 && fs[0].type == kStatus);
}

void overflowTests() {
    Rig r;
    Socket s;
    r.box.open(0);
    s.budget = 0;   // the client stops reading
    unsigned queued = 0;
    for (uint64_t t = 1000000; t < 40000000; t += 1000000) {
        uint32_t before = r.core.counters().writeDrops;
        r.core.tick(t);
        if (r.core.counters().writeDrops != before) break;
        ++queued;
    }
    // The queue holds about ten status frames, then the scan side is told no
    // at once (the core counts a dropped write) and the client is dropped.
    CHECK(queued >= 8 && queued <= 12);
    CHECK(r.box.stats().overflows == 1);
    CHECK(r.box.pump(sendTo, &s) == Outbox::Result::Overflow);
    r.box.close();
    CHECK(!r.box.push((const uint8_t*)"\x5A", 1, 0));

    // The next client gets none of the old frames, and whole frames only.
    Socket next;
    r.box.open(41000000);
    r.core.tick(41000000);
    CHECK(r.box.pump(sendTo, &next) == Outbox::Result::Idle);
    std::vector<Frame> fs;
    CHECK(frames(next.got, &fs) && fs.size() == 1 && fs[0].type == kStatus);
}

void reconnectTests() {
    Rig r;
    Socket a;
    r.box.open(0);
    passAt(r.core, 200000);   // passing 1, sent
    CHECK(r.box.pump(sendTo, &a) == Outbox::Result::Idle);

    // Passing 2: the socket takes part of it, then the connection fails.
    a.budget = 10;
    passAt(r.core, 1300000);
    CHECK(r.box.pump(sendTo, &a) == Outbox::Result::Blocked);
    a.fail = true;
    passAt(r.core, 2400000);   // passing 3: queued, never sent
    CHECK(r.box.pump(sendTo, &a) == Outbox::Result::Failed);
    r.box.close();
    CHECK(r.box.stats().pending == 2);
    // Passing 4 while nobody is connected: kept for the next client.
    passAt(r.core, 3500000);
    CHECK(r.core.counters().writeDrops == 0);
    CHECK(r.box.stats().pending == 3);

    // The new client gets 2, 3 and 4 whole and in order before anything newer,
    // and not 1 again.
    Socket b;
    clockUs = 5000000;
    r.box.open(clockUs);
    r.core.tick(5000000);   // status, queued after the resends
    CHECK(r.box.pump(sendTo, &b) == Outbox::Result::Idle);
    std::vector<Frame> fs;
    CHECK(frames(b.got, &fs));
    CHECK(passings(fs) == (std::vector<uint32_t>{2, 3, 4}));
    CHECK(fs.size() == 4 && fs.back().type == kStatus);
    CHECK(r.box.stats().resent == 3 && r.box.stats().pending == 0);

    // A resend cut short by another failure is sent whole again next time.
    r.box.close();
    passAt(r.core, 6000000);   // passing 5
    Socket c;
    c.budget = 7;
    r.box.open(7000000);
    CHECK(r.box.pump(sendTo, &c) == Outbox::Result::Blocked);
    r.box.close();
    Socket d;
    r.box.open(8000000);
    CHECK(r.box.pump(sendTo, &d) == Outbox::Result::Idle);
    CHECK(frames(d.got, &fs) && passings(fs) == std::vector<uint32_t>{5});
    // Nothing is sent twice to a client that got everything.
    r.box.close();
    Socket e;
    r.box.open(9000000);
    CHECK(r.box.pump(sendTo, &e) == Outbox::Result::Idle && e.got.empty());
}

void expiryTests() {
    Rig r;
    Socket a;
    r.box.open(0);
    CHECK(r.box.pump(sendTo, &a) == Outbox::Result::Idle);
    r.box.close();
    passAt(r.core, 1000000);    // passing 1
    passAt(r.core, 20000000);   // passing 2
    // Just too long after passing 1: only passing 2 is still worth sending.
    r.box.expire(1040000 + Outbox::kPassingKeepUs + 1);
    CHECK(r.box.stats().expired == 1 && r.box.stats().pending == 1);
    Socket b;
    r.box.open(32000000);
    CHECK(r.box.pump(sendTo, &b) == Outbox::Result::Idle);
    std::vector<Frame> fs;
    CHECK(frames(b.got, &fs) && passings(fs) == std::vector<uint32_t>{2});

    // A long gap fills the ring: the newest eight are kept.
    r.box.close();
    for (int i = 0; i < 11; ++i) passAt(r.core, 40000000 + 1100000ULL * i);   // passings 3-13
    CHECK(r.box.stats().pending == Outbox::kPassings);
    Socket c;
    r.box.open(55000000);
    CHECK(r.box.pump(sendTo, &c) == Outbox::Result::Idle);
    CHECK(frames(c.got, &fs) && passings(fs) == (std::vector<uint32_t>{6, 7, 8, 9, 10, 11, 12, 13}));

    // A client that takes no passings at all is dropped.
    Socket stuck;
    stuck.budget = 0;
    for (int i = 0; i < 9; ++i) passAt(r.core, 60000000 + 1100000ULL * i);
    CHECK(r.box.pump(sendTo, &stuck) == Outbox::Result::Overflow);
}

void passingSizeTests() {
    // The biggest passing the core can send fits a ring entry: every byte
    // escaped (LiveTime mode also escapes 0x11 and 0x13).
    struct Capture : laprf::Port {
        size_t largest = 0;
        bool write(const uint8_t*, size_t size) override {
            if (size > largest) largest = size;
            return true;
        }
        void frequencies(const uint16_t*) override {}
    } port;
    TestCore core(port);
    core.begin(0, true, 0, 3200, true);
    core.setDecoderId(0x5A5B5C5Au);
    uint64_t t = 0x5A5B5C5A5B5C5AULL;
    core.sample(0, 500, t + 110000);
    core.sample(0, 1023, t + 120000);
    core.sample(0, 500, t + 140000);
    CHECK(core.counters().txFrames >= 1);
    CHECK(port.largest > 41 && port.largest <= Outbox::kPassingBytes);
}

}  // namespace

int main() {
    frameTypeTests();
    deliveryTests();
    overflowTests();
    reconnectTests();
    expiryTests();
    passingSizeTests();
    printf("test_laprf_outbox: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
