// PC tests for the mDNS messages of the timer's name (src/mdns.h).
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include "mdns.h"

static int checks = 0, fails = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        ++checks;                                                   \
        if (!(c)) {                                                 \
            ++fails;                                                \
            printf("  FAIL %s (%s:%d)\n", #c, __FILE__, __LINE__); \
        }                                                           \
    } while (0)

namespace {

typedef std::vector<uint8_t> Bytes;

void add16(Bytes& b, uint16_t v) {
    b.push_back((uint8_t)(v >> 8));
    b.push_back((uint8_t)v);
}

void addName(Bytes& b, const std::string& dotted) {
    size_t start = 0;
    while (start < dotted.size()) {
        size_t dot = dotted.find('.', start);
        if (dot == std::string::npos) dot = dotted.size();
        b.push_back((uint8_t)(dot - start));
        b.insert(b.end(), dotted.begin() + start, dotted.begin() + dot);
        start = dot + 1;
    }
    b.push_back(0);
}

// A query header with this ID, flags and question count.
Bytes header(uint16_t id, uint16_t flags, uint16_t questions) {
    Bytes b;
    add16(b, id);
    add16(b, flags);
    add16(b, questions);
    add16(b, 0);
    add16(b, 0);
    add16(b, 0);
    return b;
}

Bytes query(const std::string& name, uint16_t type, uint16_t cls, uint16_t id = 0x1234) {
    Bytes b = header(id, 0, 1);
    addName(b, name);
    add16(b, type);
    add16(b, cls);
    return b;
}

uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }

const uint32_t kIp = 0x0A01A8C0;   // 192.168.1.10 in network order (little-endian host)

}  // namespace

int main() {
    // ---- names ----
    CHECK(mdns::validName("001") && mdns::validName("a") && mdns::validName("timer-2"));
    CHECK(mdns::validName(std::string(32, 'a').c_str()));
    CHECK(!mdns::validName(std::string(33, 'a').c_str()));
    CHECK(!mdns::validName("") && !mdns::validName("-a") && !mdns::validName("a-"));
    CHECK(!mdns::validName("Timer") && !mdns::validName("a_b") && !mdns::validName("a.b"));

    // ---- answers ----
    {
        uint8_t out[mdns::kMaxAnswer];
        size_t n = mdns::buildAnswer(out, "001", kIp, 0x1234, false);
        CHECK(n == 12 + 11 + 14 + 11 + 10 + 11 + 3);
        CHECK(get16(out) == 0 && get16(out + 2) == 0x8400 && get16(out + 4) == 0 && get16(out + 6) == 1 && get16(out + 8) == 0 && get16(out + 10) == 1);
        static const uint8_t kName[] = {3, '0', '0', '1', 5, 'l', 'o', 'c', 'a', 'l', 0};
        CHECK(memcmp(out + 12, kName, sizeof kName) == 0);
        const uint8_t* rr = out + 12 + sizeof kName;
        CHECK(get16(rr) == 1 && get16(rr + 2) == 0x8001);   // A, IN with cache flush
        CHECK(rr[4] == 0 && rr[5] == 0 && rr[6] == 0 && rr[7] == 120 && get16(rr + 8) == 4);
        CHECK(rr[10] == 192 && rr[11] == 168 && rr[12] == 1 && rr[13] == 10);
        // NSEC: of all types, the name has only A.
        rr += 14;
        CHECK(memcmp(rr, kName, sizeof kName) == 0);
        rr += sizeof kName;
        CHECK(get16(rr) == 47 && get16(rr + 2) == 0x8001 && rr[7] == 120 && get16(rr + 8) == sizeof kName + 3);
        CHECK(memcmp(rr + 10, kName, sizeof kName) == 0);
        rr += 10 + sizeof kName;
        CHECK(rr[0] == 0 && rr[1] == 1 && rr[2] == 0x40 && rr + 3 == out + n);

        // Legacy: the query's ID, its question, no cache flush.
        n = mdns::buildAnswer(out, "001", kIp, 0x1234, true);
        CHECK(n == 12 + 11 + 4 + 11 + 14);
        CHECK(get16(out) == 0x1234 && get16(out + 4) == 1 && get16(out + 6) == 1 && get16(out + 10) == 0);
        CHECK(memcmp(out + 12, kName, sizeof kName) == 0 && get16(out + 23) == 1 && get16(out + 25) == 1);
        CHECK(get16(out + 27 + sizeof kName + 2) == 1);   // the answer's class: IN only

        // The longest name fits kMaxAnswer exactly.
        CHECK(mdns::buildAnswer(out, std::string(32, 'a').c_str(), kIp, 1, false) == mdns::kMaxAnswer);
    }

    // ---- queries ----
    {
        Bytes q = query("001.local", 1, 1);
        mdns::Asked a = mdns::asked(q.data(), q.size(), "001", false);
        CHECK(a.answer && !a.unicast && a.id == 0x1234);
        q = query("001.LOCAL", 255, 0x8001);   // ANY, upper case, QU bit
        a = mdns::asked(q.data(), q.size(), "001", false);
        CHECK(a.answer && a.unicast);
        q = query("001.local", 28, 1);   // AAAA: told that there is no IPv6 here
        CHECK(mdns::asked(q.data(), q.size(), "001", false).answer && !mdns::asked(q.data(), q.size(), "001", true).answer);
        q = query("001.local", 1, 3);    // another class
        CHECK(!mdns::asked(q.data(), q.size(), "001", false).answer);
        q = query("002.local", 1, 1);
        CHECK(!mdns::asked(q.data(), q.size(), "001", false).answer);
        q = query("001.local", 1, 1);
        q[2] = 0x84;   // a response, not a query
        CHECK(!mdns::asked(q.data(), q.size(), "001", false).answer);
        CHECK(!mdns::asked(q.data(), 11, "001", false).answer);   // shorter than a header

        // Two questions, the second for us through a compression pointer
        // to the first one's ".local".
        Bytes two = header(7, 0, 2);
        addName(two, "other.local");
        add16(two, 1);
        add16(two, 1);
        two.push_back(3);
        two.insert(two.end(), {'0', '0', '1'});
        two.push_back(0xC0);
        two.push_back(12 + 6);   // "local" inside the first name
        add16(two, 1);
        add16(two, 1);
        a = mdns::asked(two.data(), two.size(), "001", false);
        CHECK(a.answer && a.id == 7);

        // Cut short anywhere: never an answer, never a read past the end.
        Bytes full = query("001.local", 1, 1);
        bool none = true;
        for (size_t len = 0; len < full.size(); ++len) none = none && !mdns::asked(full.data(), len, "001", false).answer;
        CHECK(none);
    }

    // ---- malformed names ----
    {
        char out[96];
        Bytes loop = header(0, 0, 1);
        loop.push_back(0xC0);
        loop.push_back(12);   // points at itself
        size_t pos = 12;
        CHECK(!mdns::readName(loop.data(), loop.size(), &pos, out, sizeof out));
        Bytes longLabel = header(0, 0, 1);
        longLabel.push_back(64);
        longLabel.insert(longLabel.end(), 64, 'a');
        longLabel.push_back(0);
        pos = 12;
        CHECK(!mdns::readName(longLabel.data(), longLabel.size(), &pos, out, sizeof out));
        Bytes ok = header(0, 0, 1);
        addName(ok, "001.local");
        pos = 12;
        CHECK(!mdns::readName(ok.data(), ok.size(), &pos, out, 9));   // no room for "001.local"
        pos = 12;
        CHECK(mdns::readName(ok.data(), ok.size(), &pos, out, 10) && !strcmp(out, "001.local") &&
              pos == ok.size());
    }

    printf("mdns: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
