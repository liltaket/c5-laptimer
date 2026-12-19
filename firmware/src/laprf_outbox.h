// LapRF output between the scan task and the TCP task.
//
// The scan task queues whole frames without ever waiting (push); the TCP
// task sends them (pump). A client that does not keep up overflows the queue
// and is dropped: the scan never stalls on the network.
//
// Passing records also stay in a small ring until the socket has taken all
// of their bytes. Those not sent when a connection ends (or that happen
// while no client is connected, once one has been) are sent again, first and
// whole, to the next client, with their original passing numbers. A record
// the socket did take is never sent twice: LapRF has no acknowledgement, so
// one that reached the TCP stack but not the peer cannot be told apart.
//
// No ESP-IDF in here, so the PC tests build it too. On the board the two
// sides are serialised with a short critical section.
#ifndef LAPRF_OUTBOX_H
#define LAPRF_OUTBOX_H

#include <stddef.h>
#include <stdint.h>

namespace laprftcp {

// The record type of an escaped LapRF frame; false if it is not one.
bool frameType(const uint8_t* frame, size_t size, uint16_t* type);

class Outbox {
public:
    static constexpr size_t kBytes = 1024;         // queued frames
    static constexpr unsigned kPassings = 8;
    // An escaped passing record: 41 bytes raw, every byte between the
    // start and end marks escaped in the worst case.
    static constexpr size_t kPassingBytes = 80;
    // A passing older than this is not sent to a new client.
    static constexpr uint64_t kPassingKeepUs = 30000000;

    // Bytes the socket took (0 if it would block), or negative on an error.
    typedef int (*Send)(void* context, const uint8_t* data, size_t size);
    enum class Result { Idle, Blocked, Failed, Overflow };

    struct Stats {
        uint32_t overflows;   // frames refused while a client was connected
        uint32_t resent;      // passings sent again to a later client
        uint32_t expired;     // passings given up (too old, or the ring was full)
        uint32_t pending;     // passings not yet taken by a socket
    };

    // Scan task. Queues one whole escaped frame. False if no client is
    // connected (passings are kept then, once a client has connected) or the
    // queue is full (the client is dropped at the next pump).
    bool push(const uint8_t* frame, size_t size, uint64_t nowUs);

    // TCP task.
    void open(uint64_t nowUs);   // a new client: unsent passings go first
    void close();                // the client is gone
    // Sends what is due until the socket would block or nothing is left.
    // Failed and Overflow: close the connection.
    Result pump(Send send, void* context);
    void expire(uint64_t nowUs);   // while no client is connected
    Stats stats() const;

private:
    enum : uint8_t { kPending, kQueued, kDone };
    struct Passing {
        uint64_t atUs;
        uint32_t end;   // kQueued: the queue position just past its bytes
        uint8_t size;
        uint8_t state;
        uint8_t bytes[kPassingBytes];
    };

    bool queue(const uint8_t* data, size_t size);
    bool pushPassing(const uint8_t* frame, size_t size, uint64_t nowUs);
    void retire();
    void expireOld(uint64_t nowUs);

    uint8_t ring_[kBytes];
    uint32_t head_ = 0, tail_ = 0;   // bytes ever queued / sent or dropped
    Passing passings_[kPassings];
    uint32_t first_ = 0, end_ = 0;   // passings ever retired / queued
    uint32_t resendAt_ = 0;          // the next passing to send again
    size_t offset_ = 0;              // bytes of it already sent
    bool resending_ = false;
    bool open_ = false;
    bool everOpen_ = false;
    bool overflow_ = false;
    Stats stats_ = {};
};

}  // namespace laprftcp

#endif
