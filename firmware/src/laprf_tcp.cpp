// LapRF over TCP (laprf_tcp.h).
//
// One client at a time; a new connection replaces the old one. Only this
// task touches the sockets. Received bytes go through a stream buffer to the
// scan task, which feeds the LapRF core (timing::step), so the core is only
// ever touched from that task. The core's output goes the other way through
// an Outbox (laprf_outbox.h): the scan task queues frames without waiting
// and this task sends them, so a slow or vanished scoring computer cannot
// stall the RF measurements; it is dropped instead.
#include <errno.h>
#include <stdio.h>

#include <new>

#include "laprf_tcp.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "laprf_outbox.h"
#include "lwip/sockets.h"

namespace laprftcp {
namespace {

const char* kTag = "laprf";
// Received bytes waiting for the scan task, which empties the buffer about
// every millisecond. The task only reads from the socket what fits, so a
// full buffer slows the sender down (TCP flow control) and loses nothing.
constexpr size_t kRxBytes = 512;
constexpr int kStackBytes = 4096;
// How often the task looks for queued output while a client is connected.
constexpr int kPollUs = 5000;
// Output waiting this long without the socket taking any: the peer is gone.
constexpr int64_t kStallUs = 3000000;

StreamBufferHandle_t rx;
Outbox* outbox;
int client = -1;   // this task only
// Set by this task when a new client connects, cleared by drain() once the
// old client's bytes are gone. This task writes nothing to rx meanwhile.
volatile bool rxFlush = false;
volatile bool connected = false;
char clientName[24] = "none";
volatile uint32_t connections = 0, bytesIn = 0, bytesOut = 0, dropped = 0;
volatile uint32_t stackFree = 0;   // the task's lowest free stack, bytes

struct Socket {
    int fd;
    int64_t lastProgressUs;
};

int sendSome(void* context, const uint8_t* data, size_t size) {
    Socket* s = (Socket*)context;
    int n = send(s->fd, data, size, MSG_DONTWAIT);
    if (n > 0) {
        bytesOut = bytesOut + n;
        s->lastProgressUs = esp_timer_get_time();
        return n;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
    return -1;
}

void closeClient(const char* why) {
    ESP_LOGW(kTag, "%s: %s", clientName, why);
    outbox->close();
    connected = false;
    shutdown(client, SHUT_RDWR);
    close(client);
    client = -1;
}

// -1: not now.
int listenOnPort() {
    const int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return -1;
    const int on = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kPort);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (sockaddr*)&addr, sizeof addr) == 0 && listen(s, 1) == 0) return s;
    close(s);
    return -1;
}

void serverTask(void*) {
    const int on = 1;
    int listener = listenOnPort();
    if (listener < 0) {
        // Not given up: a task that deletes itself keeps its stack while the timer scans.
        ESP_LOGE(kTag, "cannot listen on TCP %d (errno %d), tried again every 10 s", kPort, errno);
        while (listener < 0) vTaskDelay(pdMS_TO_TICKS(10000)), listener = listenOnPort();
        ESP_LOGW(kTag, "listening on TCP %d after all", kPort);
    }
    Socket out = {-1, 0};
    bool waitWritable = false;
    for (;;) {
        fd_set readable, writable;
        FD_ZERO(&readable);
        FD_ZERO(&writable);
        FD_SET(listener, &readable);
        int top = listener;
        if (client >= 0) {
            if (!rxFlush && xStreamBufferSpacesAvailable(rx) > 0) FD_SET(client, &readable);
            if (waitWritable) FD_SET(client, &writable);
            if (client > top) top = client;
        }
        timeval wait = {0, client >= 0 ? kPollUs : 500000};
        int ready = select(top + 1, &readable, &writable, nullptr, &wait);
        if (ready < 0) {
            ESP_LOGW(kTag, "select failed (errno %d)", errno);
            vTaskDelay(pdMS_TO_TICKS(100));   // never spin above the scan task
            continue;
        }
        int64_t now = esp_timer_get_time();
        if (ready > 0 && FD_ISSET(listener, &readable)) {
            sockaddr_in peer = {};
            socklen_t len = sizeof peer;
            int fd = accept(listener, (sockaddr*)&peer, &len);
            if (fd >= 0) {
                setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
                setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
                if (client >= 0) closeClient("replaced by a new connection");
                inet_ntoa_r(peer.sin_addr, clientName, sizeof clientName);
                rxFlush = true;
                outbox->open(now);
                client = fd;
                out = {fd, now};
                waitWritable = false;
                connected = true;
                connections = connections + 1;
                ESP_LOGW(kTag, "connected: %s", clientName);
            }
            // The other sets refer to the old client. The passings that waited
            // for this one go now: with eight there is no room for the next.
        } else if (client >= 0 && ready > 0 && FD_ISSET(client, &readable)) {
            uint8_t buf[128];
            size_t space = xStreamBufferSpacesAvailable(rx);
            int n = recv(client, buf, space < sizeof buf ? space : sizeof buf, 0);
            if (n <= 0) {
                closeClient("disconnected");
                continue;
            }
            bytesIn = bytesIn + n;
            xStreamBufferSend(rx, buf, n, 0);   // fits: only this task writes
        }
        if (client >= 0) {
            Outbox::Result r = outbox->pump(sendSome, &out);
            waitWritable = r == Outbox::Result::Blocked;
            if (r == Outbox::Result::Idle) out.lastProgressUs = now;
            const char* why = r == Outbox::Result::Failed     ? "send failed, closing"
                              : r == Outbox::Result::Overflow ? "not keeping up with the output, closing"
                              : waitWritable && now - out.lastProgressUs > kStallUs ? "not reading, closing"
                                                                                    : nullptr;
            if (why) {
                dropped = dropped + 1;
                closeClient(why);
            }
        } else {
            outbox->expire(now);
        }
        stackFree = uxTaskGetStackHighWaterMark(nullptr);
    }
}

}  // namespace

void begin(int priority) {
    // Both buffers in LP RAM when it has room: they never feed DMA, and the
    // main SRAM's DMA-capable heap is what Ethernet runs short of.
    struct Memory {
        Outbox outbox;
        StaticStreamBuffer_t rxControl;
        uint8_t rxBytes[kRxBytes + 1];
    };
    Memory* m = (Memory*)heap_caps_calloc_prefer(1, sizeof(Memory), 2, MALLOC_CAP_RTCRAM, MALLOC_CAP_8BIT);
    if (!m) {
        ESP_LOGE(kTag, "no memory for LapRF TCP");
        return;
    }
    rx = xStreamBufferCreateStatic(kRxBytes, 1, m->rxBytes, &m->rxControl);
    outbox = new (&m->outbox) Outbox();
    if (xTaskCreate(serverTask, "laprf_tcp", kStackBytes, nullptr, priority, nullptr) == pdPASS) return;
    ESP_LOGE(kTag, "no memory for the LapRF TCP server: LiveTime can only use USB");
    // Nobody would take what is written.
    rx = nullptr;
    outbox = nullptr;
    heap_caps_free(m);
}

bool write(const uint8_t* data, size_t size) {
    return outbox && outbox->push(data, size, (uint64_t)esp_timer_get_time());
}

void drain(void (*feed)(uint8_t byte)) {
    if (!rx) return;
    uint8_t buf[64];
    size_t n;
    if (rxFlush) {
        // A new client: what the old one sent is not for it.
        while (xStreamBufferReceive(rx, buf, sizeof buf, 0) > 0) {
        }
        rxFlush = false;
        return;
    }
    while ((n = xStreamBufferReceive(rx, buf, sizeof buf, 0)) > 0)
        for (size_t i = 0; i < n; ++i) feed(buf[i]);
}

bool clientConnected() { return connected; }
uint32_t connectionCount() { return connections; }
unsigned passingsWaiting() { return outbox ? outbox->stats().pending : 0; }
uint32_t passingsExpired() { return outbox ? outbox->stats().expired : 0; }

size_t describe(char* out, size_t cap) {
    if (!cap) return 0;
    Outbox::Stats s = outbox ? outbox->stats() : Outbox::Stats{};
    int n = snprintf(out, cap,
                     "LapRF TCP %d: client %s, %lu connections, %lu bytes in, %lu bytes out, %lu dropped "
                     "(%lu output overflows); passings: %lu waiting, %lu resent, %lu expired; stack free %lu B\n",
                     kPort, connected ? clientName : "none", (unsigned long)connections, (unsigned long)bytesIn,
                     (unsigned long)bytesOut, (unsigned long)dropped, (unsigned long)s.overflows,
                     (unsigned long)s.pending, (unsigned long)s.resent, (unsigned long)s.expired,
                     (unsigned long)stackFree);
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace laprftcp
