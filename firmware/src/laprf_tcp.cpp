// LapRF over TCP, like the ImmersionRC LapRF 8-Way's Ethernet port (5403).
//
// One client at a time; a new connection replaces the old one. Received bytes
// go through a stream buffer to the scan task, which feeds the LapRF core
// (nodelink::step), so the core is only ever touched from that task. Output
// is written from the scan task with a short send timeout: a slow or vanished
// scoring computer must not stall the RF measurements.
#include <stdio.h>
#include <string.h>

#include "c5lt.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

namespace laprftcp {
namespace {

const char* kTag = "laprf";
StreamBufferHandle_t rx;
volatile int client = -1;
char clientName[24] = "none";
volatile uint32_t connections = 0, bytesIn = 0, bytesOut = 0, sendFailures = 0;

void closeClient(int fd) {
    if (fd < 0) return;
    if (client == fd) client = -1;
    shutdown(fd, SHUT_RDWR);
    close(fd);
}

void serverTask(void*) {
    int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int on = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kPort);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listener, (sockaddr*)&addr, sizeof addr) != 0 || listen(listener, 1) != 0) {
        ESP_LOGE(kTag, "cannot listen on TCP %d", kPort);
        vTaskDelete(nullptr);
        return;
    }
    // Waits for a connection and, while one is open, for its data. A second
    // connection replaces the first.
    for (;;) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(listener, &fds);
        int current = client;
        int top = listener;
        if (current >= 0) {
            FD_SET(current, &fds);
            if (current > top) top = current;
        }
        if (select(top + 1, &fds, nullptr, nullptr, nullptr) <= 0) continue;
        if (FD_ISSET(listener, &fds)) {
            sockaddr_in peer = {};
            socklen_t len = sizeof peer;
            int fd = accept(listener, (sockaddr*)&peer, &len);
            if (fd >= 0) {
                setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
                setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
                timeval timeout = {0, 20000};   // 20 ms
                setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
                if (current >= 0) {
                    ESP_LOGW(kTag, "%s replaced by a new connection", clientName);
                    closeClient(current);
                }
                inet_ntoa_r(peer.sin_addr, clientName, sizeof clientName);
                xStreamBufferReset(rx);
                client = fd;
                connections = connections + 1;
                ESP_LOGW(kTag, "connected: %s", clientName);
                current = fd;
            }
        }
        if (current >= 0 && FD_ISSET(current, &fds)) {
            uint8_t buf[256];
            int n = recv(current, buf, sizeof buf, 0);
            if (n <= 0) {
                ESP_LOGW(kTag, "disconnected: %s", clientName);
                closeClient(current);
                continue;
            }
            bytesIn = bytesIn + n;
            // The scan task empties this about every millisecond; if it ever
            // fills, waiting here just slows the sender down (TCP flow control).
            size_t done = 0;
            while (done < (size_t)n) done += xStreamBufferSend(rx, buf + done, n - done, pdMS_TO_TICKS(100));
        }
    }
}

}  // namespace

void begin() {
    rx = xStreamBufferCreate(2048, 1);
    xTaskCreate(serverTask, "laprf_tcp", 4096, nullptr, 11, nullptr);
}

bool write(const uint8_t* data, size_t size) {
    int fd = client;
    if (fd < 0) return false;
    size_t done = 0;
    while (done < size) {
        int n = send(fd, data + done, size - done, 0);
        if (n <= 0) break;
        done += n;
    }
    if (done == size) {
        bytesOut = bytesOut + size;
        return true;
    }
    sendFailures = sendFailures + 1;
    // A packet cut in half would corrupt the stream: drop the connection.
    // The scoring software reconnects.
    if (done) {
        ESP_LOGW(kTag, "send stalled mid-packet, closing %s", clientName);
        closeClient(fd);
    }
    return false;
}

void drain(void (*feed)(uint8_t byte)) {
    if (!rx) return;
    uint8_t buf[64];
    size_t n;
    while ((n = xStreamBufferReceive(rx, buf, sizeof buf, 0)) > 0)
        for (size_t i = 0; i < n; ++i) feed(buf[i]);
}

size_t describe(char* out, size_t cap) {
    if (!cap) return 0;
    int n = snprintf(out, cap,
                     "LapRF TCP %d: client %s, %lu connections, %lu bytes in, %lu bytes out, %lu send failures\n",
                     kPort, client >= 0 ? clientName : "none", (unsigned long)connections, (unsigned long)bytesIn,
                     (unsigned long)bytesOut, (unsigned long)sendFailures);
    return n < 0 ? 0 : ((size_t)n < cap ? (size_t)n : cap - 1);
}

}  // namespace laprftcp
