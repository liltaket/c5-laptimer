// What src/laprf_tcp.cpp uses of ESP-IDF, for test_laprf_tcp.cpp: run.sh makes
// the headers it includes this one. The sockets are the PC's own. One
// processor, as on the timer: the server's task has it from when select()
// returns until it calls it again, and the test, which is the scan task, in
// between (the server has the higher priority).
#pragma once

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include <deque>
#include <mutex>

extern std::mutex cpu;
int64_t esp_timer_get_time();
void taskWait(unsigned ms);   // gives the processor away meanwhile

inline int taskSelect(int n, fd_set* r, fd_set* w, fd_set* e, timeval* t) {
    cpu.unlock();
    const int ready = select(n, r, w, e, t);
    cpu.lock();
    return ready;
}
#define select taskSelect
#define bind testBind   // to a port that is free
int testBind(int fd, const sockaddr* a, socklen_t n);
#define inet_ntoa_r(a, out, n) inet_ntop(AF_INET, &(a), out, n)

#define ESP_LOGE(tag, ...) ((void)(tag), (void)snprintf(nullptr, 0, __VA_ARGS__))
#define ESP_LOGW ESP_LOGE

typedef void* TaskHandle_t;
#define pdPASS 1
int xTaskCreate(void (*)(void*), const char*, int, void*, int, TaskHandle_t*);
#define pdMS_TO_TICKS(x) (x)
#define vTaskDelay taskWait
inline void vTaskDelete(TaskHandle_t) {}
inline uint32_t uxTaskGetStackHighWaterMark(TaskHandle_t) { return 1000; }

struct StreamBuffer { std::deque<uint8_t> bytes; size_t max; };
typedef StreamBuffer* StreamBufferHandle_t;
struct StaticStreamBuffer_t { void* a; };
inline StreamBufferHandle_t xStreamBufferCreateStatic(size_t max, size_t, uint8_t*, StaticStreamBuffer_t*) { static StreamBuffer b; b.max = max; return &b; }
inline size_t xStreamBufferSpacesAvailable(StreamBufferHandle_t b) { return b->max - b->bytes.size(); }
inline size_t xStreamBufferSend(StreamBufferHandle_t b, const uint8_t* d, size_t n, int) {
    if (n > xStreamBufferSpacesAvailable(b)) n = xStreamBufferSpacesAvailable(b);
    b->bytes.insert(b->bytes.end(), d, d + n);
    return n;
}
inline size_t xStreamBufferReceive(StreamBufferHandle_t b, uint8_t* out, size_t n, int) {
    if (n > b->bytes.size()) n = b->bytes.size();
    for (size_t i = 0; i < n; ++i) out[i] = b->bytes.front(), b->bytes.pop_front();
    return n;
}

#define MALLOC_CAP_8BIT 4
#define MALLOC_CAP_RTCRAM 8
inline void* heap_caps_calloc_prefer(size_t n, size_t size, int, ...) { return calloc(n, size); }
#define heap_caps_free free
