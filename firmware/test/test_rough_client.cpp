// PC test: LapRF clients that misbehave, against the core and the outbox
// together, with the sanitizers. Random, from numbers that can be repeated:
//
//   test_rough_client [rounds] [first round]
//
// Clients send whole, cut, changed and random frames in pieces of any size,
// ask for everything at once, read all, some or nothing, vanish and come back.
// Meanwhile passes come. What must hold: a client that reads gets whole frames
// only; every pass's number comes once at most and in order over all
// connections, or is counted as given up; the seats' settings are always ones
// the scan can take; and no state keeps a good client from working.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <set>
#include <vector>

#include "flights.h"
#include "laprf_outbox.h"
#include "laprf_usb.h"

static int checks = 0, fails = 0;
static void check(bool good, const char* what, int line) {
    ++checks;
    if (good) return;
    ++fails;
    printf("  FAIL %s (%s:%d)\n", what, __FILE__, line);
}
#define CHECK(c) check((c), #c, __LINE__)

namespace {

using flights::Random;
using Bytes = std::vector<uint8_t>;

unsigned upTo(Random& r, unsigned n) { return (unsigned)(r.uniform() * n); }

struct Finder : laprf::PassFinder {
    std::vector<Pass> next[8];
    unsigned stopped = 0, retunes = 0;
    bool sample(unsigned seat, uint16_t, uint64_t tUs, float threshold, Pass* out) override {
        CHECK(seat < 8 && threshold >= 0 && threshold <= 4096);
        if (next[seat].empty() || next[seat][0].peakUs > tUs) return false;
        *out = next[seat][0];
        next[seat].erase(next[seat].begin());
        return true;
    }
    void stop(unsigned seat, bool) override { CHECK(seat < 8), ++stopped; }
    void retuned(unsigned seat) override { CHECK(seat < 8), ++retunes; }
    float enter(unsigned, float t) const override { return t; }
};

struct Port : laprf::Port {
    laprftcp::Outbox out;
    uint64_t now = 0;
    bool saves = true;
    Bytes saved;
    bool write(const uint8_t* d, size_t n) override { return out.push(d, n, now); }
    void frequencies(const uint16_t* mhz) override {
        for (int i = 0; i < 8; ++i) CHECK(!mhz[i] || (mhz[i] >= 5000 && mhz[i] <= 6000));
    }
    void gains(const uint16_t* g) override {
        for (int i = 0; i < 8; ++i) CHECK(g[i] <= 89);
    }
    bool loadConfiguration(uint8_t* d, size_t n) override {
        if (saved.size() != n) return false;
        memcpy(d, saved.data(), n);
        return true;
    }
    bool saveConfiguration(const uint8_t* d, size_t n) override {
        if (saves) saved.assign(d, d + n);
        return saves;
    }
};

// What a client reads, taken apart.
struct Reader {
    Bytes frame;
    bool in = false;
    std::vector<uint32_t> numbers;   // of passes
    std::map<uint16_t, int> types;
    void take(const uint8_t* d, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            if (d[i] == 0x5A) {
                CHECK(!in);
                in = true, frame.clear();
            }
            CHECK(in);
            if (!in) return;
            frame.push_back(d[i]);
            if (d[i] == 0x5B) whole();
        }
    }
    void whole() {
        in = false;
        Bytes raw;
        for (size_t i = 0; i < frame.size(); ++i) raw.push_back(frame[i] == 0x5C && i + 1 < frame.size() ? (uint8_t)(frame[++i] - 0x40) : frame[i]);
        CHECK(raw.size() >= 8 && raw.size() == (size_t)(raw[1] | raw[2] << 8));
        if (raw.size() < 8) return;
        const uint16_t crc = (uint16_t)(raw[3] | raw[4] << 8), type = (uint16_t)(raw[5] | raw[6] << 8);
        raw[3] = raw[4] = 0;
        CHECK(laprf::crc16Arc(raw.data(), raw.size()) == crc);
        ++types[type];
        if (type != 0xDA09) return;
        for (size_t i = 7; i + 1 < raw.size() - 1; i += 2 + raw[i + 1])
            if (raw[i] == 0x21) numbers.push_back(raw[i + 2] | raw[i + 3] << 8 | raw[i + 4] << 16 | (uint32_t)raw[i + 5] << 24);
    }
};

const uint16_t kTypes[] = {0xDA01, 0xDA02, 0xDA04, 0xDA07, 0xDA08, 0xDA09, 0xDA0A, 0xDA0C, 0xDA0D, 0xFFFF, 0x0000};

Bytes randomFrame(Random& r) {
    Bytes p;
    const uint16_t type = kTypes[upTo(r, sizeof kTypes / sizeof *kTypes)];
    for (unsigned k = upTo(r, 7); k; --k) {
        p.push_back(r.uniform() < 0.3 ? 1 : (uint8_t)(r.uniform() < 0.8 ? 0x20 + upTo(r, 7) : upTo(r, 256)));
        static const uint8_t sizes[] = {0, 1, 2, 4, 8};
        const uint8_t n = r.uniform() < 0.9 ? sizes[upTo(r, 5)] : (uint8_t)upTo(r, 256);
        p.push_back(n);
        for (unsigned i = 0; i < n; ++i) p.push_back((uint8_t)(r.uniform() < 0.5 ? upTo(r, 9) : upTo(r, 256)));
    }
    if (r.uniform() < 0.1 && !p.empty()) p.resize(upTo(r, (unsigned)p.size()));
    if (p.size() > 504) p.resize(504);
    uint8_t out[1100];
    const size_t n = laprf::encodeFrame(type, p.data(), p.size(), out, sizeof out, true);
    Bytes f(out, out + n);
    const double what = r.uniform();
    if (what < 0.1 && n) f[upTo(r, (unsigned)n)] ^= (uint8_t)(1u << upTo(r, 8));
    else if (what < 0.15 && n) f.resize(upTo(r, (unsigned)n));
    else if (what < 0.2) f.assign(upTo(r, 700), (uint8_t)upTo(r, 256));
    else if (what < 0.25)
        for (uint8_t& b : f) b = (uint8_t)upTo(r, 256);
    return f;
}

struct Pipe {   // a socket: takes so many bytes, then none
    Reader* reader;
    Random* r;
    size_t room;
    bool broken = false;
};
int put(void* ctx, const uint8_t* d, size_t n) {
    Pipe* p = (Pipe*)ctx;
    if (p->broken) return -1;
    size_t k = n < p->room ? n : p->room;
    if (k > 1 && p->r->uniform() < 0.5) k = 1 + upTo(*p->r, (unsigned)k);
    p->reader->take(d, k);
    p->room -= k;
    return (int)k;
}

// All of it, however little the socket takes at a time.
bool all(Port& port, Pipe& pipe) {
    laprftcp::Outbox::Result result;
    do result = port.out.pump(put, &pipe);
    while (result == laprftcp::Outbox::Result::Blocked && pipe.room);
    return result == laprftcp::Outbox::Result::Idle;
}

void round(uint64_t seed) {
    Random r(seed);
    Port port;
    Finder finder;
    laprf::Core core(port);
    core.setFinder(&finder);
    port.now = r.uniform() < 0.5 ? 1000000 : 0xFFFFFFFFull - 5000000;
    core.begin(port.now, true, 5800, 2300, true);
    std::set<uint32_t> got;   // its passes, by number
    uint32_t count = 0, latest = 0;
    static uint32_t* counter;
    counter = &count;
    core.onPass = [](uint8_t, uint64_t, uint16_t) { ++*counter; };
    uint32_t before = 0;   // made before the first client: nobody's
    for (int c = 0, clients = 2 + (int)upTo(r, 5); c < clients; ++c) {
        // Nobody for a while, or straight after.
        const int gone = r.uniform() < 0.4 ? 0 : (int)upTo(r, 60000);
        core.setClient(false, port.now);
        for (int ms = 0; ms < gone; ms += 10) {
            port.now += 10000;
            port.out.expire(port.now);
            core.tick(port.now);
            if (r.uniform() < 0.002) core.reportPass((uint8_t)upTo(r, 8), port.now, 3000);
        }
        if (!c) before = count;
        core.setClient(true, port.now);
        port.out.open(port.now);
        Reader reader;
        Pipe pipe{&reader, &r, 0};
        const double reads = r.uniform() < 0.3 ? 0 : r.uniform() < 0.3 ? 40 : 100000;   // bytes a millisecond
        const double talks = r.uniform() < 0.5 ? 0.02 : r.uniform() < 0.5 ? 0.5 : 0;
        Bytes in;
        for (int ms = 0, life = (int)upTo(r, 8000); ms < life; ++ms) {
            port.now += 1000;
            if (r.uniform() < talks) {
                const Bytes f = randomFrame(r);
                in.insert(in.end(), f.begin(), f.end());
            }
            const size_t n = std::min<size_t>(in.size(), upTo(r, 513));
            for (size_t i = 0; i < n; ++i) core.feed(in[i], port.now);
            in.erase(in.begin(), in.begin() + (long)n);
            for (uint8_t s = 0; s < 8; ++s) core.sample(s, (uint16_t)upTo(r, 1100), port.now);
            if (r.uniform() < 0.003) core.reportPass((uint8_t)upTo(r, 8), port.now, 3000);
            core.tick(port.now);
            pipe.room = std::min<size_t>(4000, pipe.room + (size_t)reads);
            if (r.uniform() < 0.0002) pipe.broken = true;
            const laprftcp::Outbox::Result result = port.out.pump(put, &pipe);
            if (result == laprftcp::Outbox::Result::Failed || result == laprftcp::Outbox::Result::Overflow) break;
        }
        port.out.close();
        for (uint32_t n : reader.numbers) {
            CHECK(!got.count(n));
            CHECK(n > latest && n <= count);
            latest = n;
            got.insert(n);
        }
    }
    // At last a good one: it has to be told, and to be answered.
    core.setClient(true, port.now);
    port.now += 200000;
    core.tick(port.now);
    port.out.open(port.now);
    Reader reader;
    Pipe pipe{&reader, &r, 1000000};
    auto ask = [&](uint16_t type, Bytes payload) {
        uint8_t f[200];
        const size_t n = laprf::encodeFrame(type, payload.data(), payload.size(), f, sizeof f, true);
        for (size_t i = 0; i < n; ++i) core.feed(f[i], port.now);
        CHECK(all(port, pipe));
    };
    ask(0xDA02, {});
    CHECK(reader.types[0xDA02] == 8);
    ask(0xDA08, {});
    CHECK(reader.types[0xDA08] == 1);
    ask(0xDA04, {0x20, 1, 1});
    ask(0xDA04, {0x20, 0});
    CHECK(reader.types[0xDA04] == 1);
    ask(0xDA04, {0x20, 1, 0});
    ask(0xDA07, {0x26, 4, 0xE8, 3, 0, 0});
    port.now += 100000000;
    core.reportPass(0, port.now, 3000);
    CHECK(all(port, pipe));
    for (uint32_t n : reader.numbers) CHECK(n > latest && !got.count(n)), latest = n, got.insert(n);
    CHECK(latest == count);
    // The others are counted as given up.
    CHECK(count - before - got.size() == port.out.stats().expired);
    CHECK(!port.out.stats().pending);
}

}  // namespace

int main(int argc, char** argv) {
    const int n = argc > 1 ? atoi(argv[1]) : 60;
    const uint64_t first = argc > 2 ? strtoull(argv[2], nullptr, 10) : 1;
    for (int i = 0; i < n; ++i) {
        const int was = fails;
        round(first + (uint64_t)i);
        if (fails != was) printf("  in round %llu\n", (unsigned long long)(first + (uint64_t)i));
        if (fails > 20) break;
    }
    printf("test_rough_client: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
