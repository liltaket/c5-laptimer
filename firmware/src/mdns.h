// mDNS messages for a device's name (RFC 6762): queries for <name>.local
// and the answers with its IPv4 address, and that there is no other. A Mac
// waits 5 s for an IPv6 address otherwise, at every new connection. No
// ESP-IDF in here, so the PC tests (test/test_mdns.cpp) run this exact code;
// mdns_socket.cpp does the sockets.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mdns {

constexpr uint16_t kPort = 5353;
constexpr uint32_t kGroup = 0xE00000FB;   // 224.0.0.251
constexpr uint32_t kTtl = 120;            // seconds
constexpr size_t kMaxName = 32;
// The longest answer buildAnswer() writes (not a legacy one, for kMaxName).
constexpr size_t kMaxAnswer = 12 + 3 * (kMaxName + 8) + 14 + 13;

// 1-32 of a-z, 0-9 and '-', not starting or ending with '-'.
bool validName(const char* name);

// Reads a (possibly compressed) name at *pos into dotted lower case and
// moves *pos past it. False if malformed or longer than cap allows.
bool readName(const uint8_t* msg, size_t size, size_t* pos, char* out, size_t cap);

struct Asked {
    bool answer = false;    // a query for our IPv4 or IPv6 address, or ANY
    bool unicast = false;   // one of those asks for a unicast reply
    uint16_t id = 0;        // the query's ID
};
// What a received message asks of the device called name (without .local).
// legacy: a one-shot query from a port other than 5353, which gets no answer
// about IPv6.
Asked asked(const uint8_t* msg, size_t size, const char* name, bool legacy);

// A response with our A record (ip in network order) into out, at least
// kMaxAnswer bytes; returns its size. With it an NSEC record: there is no
// other. A legacy one has the query's ID and question instead, and no
// cache-flush bit.
size_t buildAnswer(uint8_t* out, const char* name, uint32_t ip, uint16_t id, bool legacy);

}  // namespace mdns
