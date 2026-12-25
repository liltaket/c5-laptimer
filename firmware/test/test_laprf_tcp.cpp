// PC test: the LapRF server itself (src/laprf_tcp.cpp), with real connections
// on this PC, and with clients that come and go, send nonsense, hang up in the
// middle of a frame or never read (test/tcp_stub.h has the processor).
//
//   test_laprf_tcp [clients] [random number]
#include <fcntl.h>
#include <signal.h>

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "flights.h"
#include "laprf_tcp.h"
#include "laprf_usb.h"
#include "tcp_stub.h"
#undef select
#undef bind

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) ++fails, printf("  FAIL %s (%s:%d)\n", #c, __FILE__, __LINE__); } while (0)

std::mutex cpu;
// Twenty times as fast as the PC's: the server gives a silent client 3 s.
int64_t esp_timer_get_time() {
    static const auto start = std::chrono::steady_clock::now();
    return 1000000 + 20 * std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
}
void taskWait(unsigned ms) {
    cpu.unlock();
    std::this_thread::sleep_for(std::chrono::microseconds(ms * 1000));
    cpu.lock();
}
static bool noMemory = false;
int xTaskCreate(void (*f)(void*), const char*, int, void* arg, int, TaskHandle_t*) {
    if (noMemory) return 0;
    std::thread([=] { cpu.lock(), f(arg); }).detach();
    return 1;
}
static int port = 0;
int testBind(int fd, const sockaddr* a, socklen_t n) {
    sockaddr_in to = *(const sockaddr_in*)a;
    to.sin_port = 0;
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int e = bind(fd, (sockaddr*)&to, n);
    getsockname(fd, (sockaddr*)&to, &n);
    port = ntohs(to.sin_port);
    return e;
}

namespace {

size_t heard = 0;   // bytes the core got

// Runs the server until done(), for a second of the PC's at most.
template <typename F>
bool until(F done) {
    for (int i = 0; i < 20000; ++i) {
        if (done()) return true;
        cpu.unlock();
        std::this_thread::sleep_for(std::chrono::microseconds(50));
        cpu.lock();
        laprftcp::drain([](uint8_t) { ++heard; });
    }
    return done();
}

struct Client {
    int fd;
    std::string in;
    explicit Client(int buffer = 0) : fd(socket(AF_INET, SOCK_STREAM, 0)) {
        if (buffer) setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buffer, sizeof buffer);
        sockaddr_in to = {};
        to.sin_family = AF_INET;
        to.sin_port = htons((uint16_t)port);
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        CHECK(connect(fd, (sockaddr*)&to, sizeof to) == 0);
        fcntl(fd, F_SETFL, O_NONBLOCK);
    }
    void leave(bool rudely) {
        const linger now = {1, 0};
        if (rudely) setsockopt(fd, SOL_SOCKET, SO_LINGER, &now, sizeof now);
        close(fd);
        fd = -1;
    }
    ~Client() { if (fd >= 0) close(fd); }
    // Reads what there is. False: the server hung up.
    bool read() {
        char b[4096];
        for (;;) {
            const ssize_t n = recv(fd, b, sizeof b, 0);
            if (n == 0 || (n < 0 && errno != EAGAIN)) return false;
            if (n < 0) return true;
            in.append(b, (size_t)n);
        }
    }
    void send(const std::string& s) { (void)!::send(fd, s.data(), s.size(), MSG_NOSIGNAL); }
    // The numbers of the passings it has read whole.
    std::vector<unsigned> numbers() const {
        std::vector<unsigned> all;
        for (size_t at = 0; (at = in.find("PASS", at)) != std::string::npos && at + 12 <= in.size(); at += 12)
            all.push_back((unsigned)strtoul(in.substr(at + 4, 8).c_str(), nullptr, 16));
        return all;
    }
};

unsigned number = 0;
bool passing() {
    char text[13];
    snprintf(text, sizeof text, "PASS%08x", ++number);
    uint8_t f[64];
    return laprftcp::write(f, laprf::encodeFrame(0xDA09, (const uint8_t*)text, 12, f, sizeof f));
}
bool status() {
    uint8_t payload[60] = {}, f[200];
    return laprftcp::write(f, laprf::encodeFrame(0xDA0A, payload, sizeof payload, f, sizeof f));
}

bool connected(uint32_t before) {
    return until([&] { return laprftcp::connectionCount() != before && laprftcp::clientConnected(); });
}

}  // namespace

int main(int argc, char** argv) {
    const int clients = argc > 1 ? atoi(argv[1]) : 60;
    flights::Random r(argc > 2 ? (uint64_t)atoi(argv[2]) : 1);
    signal(SIGPIPE, SIG_IGN);   // lwIP has none
    std::unique_lock<std::mutex> mine(cpu);
    CHECK(!laprftcp::write((const uint8_t*)"x", 1));
    // No task for it: nothing is taken in that would never leave.
    noMemory = true;
    laprftcp::begin(11);
    CHECK(!laprftcp::write((const uint8_t*)"x", 1) && !laprftcp::passingsWaiting() && !laprftcp::clientConnected());
    laprftcp::drain([](uint8_t) {});
    noMemory = false;
    laprftcp::begin(11);
    CHECK(until([] { return port != 0; }));
    CHECK(!passing());   // nobody has asked yet

    // Eight passings wait, all there is room for; the next one comes as soon
    // as the client is there.
    {
        Client first;
        CHECK(connected(0));
        first.leave(false);
        CHECK(until([] { return !laprftcp::clientConnected(); }));
        const unsigned from = number + 1;
        for (int i = 0; i < 8; ++i) CHECK(passing());
        CHECK(laprftcp::passingsWaiting() == 8);
        const uint32_t before = laprftcp::connectionCount();
        Client c;
        CHECK(connected(before));
        CHECK(passing());
        CHECK(until([&] { return !c.read() || c.numbers().size() == 9; }));
        CHECK(c.numbers().size() == 9 && c.numbers().front() == from);
        CHECK(laprftcp::clientConnected());
        c.leave(false);
        CHECK(until([] { return !laprftcp::clientConnected(); }));
    }

    int quiet = 0, slow = 0, replaced = 0;
    for (int i = 0; i < clients; ++i) {
        const uint32_t before = laprftcp::connectionCount();
        const unsigned waited = laprftcp::passingsWaiting();
        Client c(r.uniform() < 0.2 ? 2048 : 0);
        CHECK(connected(before));
        const double what = r.uniform();
        if (what < 0.4) {
            // One that reads: it gets each passing once, in order, the ones
            // that waited first.
            const unsigned from = number;
            unsigned pushed = 0;
            for (int k = (int)r.in(0, 30); k > 0; --k) {
                if (r.uniform() < 0.5) c.send(std::string((size_t)r.in(1, 900), (char)r.in(0, 255)));
                if (r.uniform() < 0.6) pushed += passing();
                if (r.uniform() < 0.3) status();
                taskWait(1);
                laprftcp::drain([](uint8_t) { ++heard; });
                // The server's task goes first on the timer. A busy PC can hold
                // it up until the output is too much for the queue.
                CHECK(until([&] { return !c.read() || laprftcp::passingsWaiting() < 4; }));
            }
            CHECK(pushed == number - from);
            CHECK(until([&] { return c.read() && c.numbers().size() >= waited + pushed; }));
            const std::vector<unsigned> got = c.numbers();
            CHECK(got.size() == waited + pushed);
            for (size_t k = 1; k < got.size(); ++k) CHECK(got[k] == got[k - 1] + 1);
            CHECK(got.empty() || got.back() == number);
            ++quiet;
        } else if (what < 0.5) {
            // One that never reads, and does not go: it is hung up on, and
            // nothing before that waits for it.
            const int64_t from = esp_timer_get_time();
            CHECK(until([&] { while (status()) {} return !laprftcp::clientConnected(); }));
            CHECK(esp_timer_get_time() - from < 10000000);
            ++slow;
        } else if (what < 0.7) {
            // Another one takes its place, with this one still there.
            const uint32_t then = laprftcp::connectionCount();
            Client next;
            CHECK(connected(then));
            CHECK(until([&] { return !c.read(); }));
            passing();
            CHECK(until([&] { next.read(); return !next.numbers().empty(); }));
            ++replaced;
        } else {
            for (int k = (int)r.in(0, 6); k > 0; --k) {
                if (r.uniform() < 0.5) c.send(std::string((size_t)r.in(1, 3000), (char)r.in(0, 255)));
                if (r.uniform() < 0.4) passing();
            }
        }
        if (c.fd >= 0) c.leave(r.uniform() < 0.5);
        CHECK(until([] { return !laprftcp::clientConnected(); }));
        if (r.uniform() < 0.5)
            for (int k = (int)r.in(0, 12); k > 0; --k) CHECK(passing());
        CHECK(laprftcp::passingsWaiting() <= 8);
        char text[600];
        CHECK(laprftcp::describe(text, sizeof text) > 0);
    }
    printf("test_laprf_tcp: %d clients read, %d never did, %d were replaced; %zu bytes from them\n", quiet, slow, replaced, heard);
    printf("test_laprf_tcp: %d checks, %d failed\n", checks, fails);
    fflush(stdout);
    _exit(fails ? 1 : 0);   // the server's task runs on
}
