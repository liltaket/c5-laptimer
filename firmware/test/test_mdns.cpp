// PC tests for the mDNS messages of the timer's name (src/mdns.h).
#include <stdio.h>
#include <string.h>

#include <string>
#include <utility>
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

    // ---- who else has the name ----
    {
        uint8_t out[mdns::kMaxAnswer], ask[mdns::kMaxQuery];
        uint32_t ip = 0, other = 0, their = 0;
        memcpy(&ip, "\xC0\xA8\x01\x07", 4);
        memcpy(&their, "\xC0\xA8\x01\x09", 4);
        size_t n = mdns::buildQuery(ask, "timer");
        CHECK(mdns::asked(ask, n, "timer", false).answer && !mdns::asked(ask, n, "timer", false).unicast);
        CHECK(mdns::buildQuery(ask, std::string(32, 'a').c_str()) == mdns::kMaxQuery);
        CHECK(!mdns::givenTo(ask, n, "timer", ip, &other));   // a question
        n = mdns::buildAnswer(out, "timer", their, 0, false);
        CHECK(mdns::givenTo(out, n, "timer", ip, &other) && other == their);
        CHECK(!mdns::givenTo(out, n, "timer", their, &other));   // our own, heard again
        CHECK(!mdns::givenTo(out, n, "001", ip, &other));
        bool none = true;
        for (size_t len = 0; len < 12 + 13 + 10 + 4; ++len) {
            Bytes cut(out, out + len);   // of its own size, so that a read past it is caught
            none = none && !mdns::givenTo(cut.data(), len, "timer", ip, &other);
        }
        CHECK(none);
        // Behind a question, a record with a longer name than any of ours,
        // and one that goes away; the name by a pointer.
        Bytes b = header(0, 0x8400, 1);
        b[7] = 3;
        addName(b, "timer.local");
        add16(b, 1), add16(b, 1);
        addName(b, std::string(60, 'x') + "._http._tcp.local");
        add16(b, 16), add16(b, 0x8001), add16(b, 0), add16(b, 120), add16(b, 1), b.push_back(0);
        for (int ttl : {0, 120}) {
            add16(b, 0xC00C), add16(b, 1), add16(b, 0x8001), add16(b, 0), add16(b, (uint16_t)ttl), add16(b, 4);
            b.insert(b.end(), (uint8_t*)&their, (uint8_t*)&their + 4);
            CHECK(mdns::givenTo(b.data(), b.size(), "timer", ip, &other) == (ttl > 0));
            b[7] = 3;
        }
        Bytes loop = header(0, 0x8400, 0);
        loop[7] = 1;
        loop.push_back(0xC0), loop.push_back(12);   // points at itself
        add16(loop, 1), add16(loop, 1), add16(loop, 0), add16(loop, 120), add16(loop, 4), add16(loop, 0), add16(loop, 0);
        CHECK(!mdns::givenTo(loop.data(), loop.size(), "timer", ip, &other));
    }

    // ---- one name, several timers ----
    {
        struct Timer {
            uint32_t ip = 0;
            mdns::Shared name{"timer"};
            bool on = false;
            unsigned sent = 0;
        };
        // lost: so many of a hundred messages do not come. Every one hears the
        // rest, and itself, one step after it was sent.
        struct Net {
            std::vector<Timer> t;
            std::vector<std::pair<const Timer*, Bytes>> way;
            uint32_t ms = 0xFFFFF000;   // the clock goes round meanwhile
            unsigned lost = 0, seed = 1;
            explicit Net(int n) : t(n) {
                for (int i = 0; i < n; ++i) {
                    const uint8_t a[4] = {192, 168, 1, (uint8_t)(20 - i)};   // the last one is the lowest
                    memcpy(&t[i].ip, a, 4);
                }
            }
            void send(Timer& from, const uint8_t* m, size_t n) {
                ++from.sent;
                way.push_back({&from, Bytes(m, m + n)});
            }
            void arrive() {
                const auto now = std::move(way);
                way.clear();
                for (const auto& [from, m] : now)
                    for (Timer& to : t) {
                        seed = seed * 1103515245 + 12345;
                        if (!to.on || (&to != from && (seed >> 16) % 100 < lost)) continue;
                        to.name.heard(m.data(), m.size(), ms);
                        if (to.name.ours() && mdns::asked(m.data(), m.size(), "timer", false).answer) answer(to);
                    }
            }
            void answer(Timer& x) {
                uint8_t m[mdns::kMaxAnswer];
                send(x, m, mdns::buildAnswer(m, "timer", x.ip, 0, false));
            }
            void run(uint32_t forMs) {
                for (uint32_t end = ms + forMs; ms != end; ms += 50) {
                    arrive();
                    for (Timer& x : t) {
                        if (!x.on) continue;
                        const mdns::Shared::Do now = x.name.step(ms);
                        uint8_t m[mdns::kMaxQuery];
                        if (now == mdns::Shared::Do::Ask) send(x, m, mdns::buildQuery(m, "timer"));
                        if (now == mdns::Shared::Do::Announce) answer(x);
                    }
                }
            }
            void turn(int i, bool on) {
                t[i].on = on;
                t[i].name.start(on ? t[i].ip : 0, ms);
            }
            // Whose it is; -1 nobody's, -2 more than one's.
            int whose() const {
                int who = -1;
                for (size_t i = 0; i < t.size(); ++i)
                    if (t[i].on && t[i].name.ours()) who = who == -1 ? (int)i : -2;
                return who;
            }
        };
        Net one(1);
        one.turn(0, true);
        one.run(700);
        CHECK(one.whose() == -1);   // it asks first
        one.run(100);
        CHECK(one.whose() == 0);
        one.run(3600000);
        CHECK(one.whose() == 0 && one.t[0].sent == 6);   // and is quiet afterwards

        Net two(2);
        two.turn(0, true);
        two.run(5000);
        two.turn(1, true);   // a lower address, but it came later
        two.run(300000);
        CHECK(two.whose() == 0);
        two.turn(0, false);
        two.run(61000);
        CHECK(two.whose() == 1);
        two.turn(0, true);
        two.run(5000);
        CHECK(two.whose() == 1);

        Net many(4);   // a switch gives them power at once
        for (int i = 0; i < 4; ++i) many.turn(i, true);
        many.run(5000);
        CHECK(many.whose() == 3);
        const unsigned sent = many.t[3].sent;
        many.run(3600000);
        CHECK(many.whose() == 3 && many.t[3].sent - sent <= 4 * 3 * 60);   // the rest ask once a minute

        // A bad network: soon one has it, and the same one afterwards.
        int settled = 0;
        for (unsigned seed = 1; seed <= 200; ++seed) {
            Net bad(4);
            bad.lost = 30, bad.seed = seed;
            for (int i = 0; i < 4; ++i) bad.turn(i, true);
            bad.run(180000);
            settled += bad.whose() >= 0;
        }
        printf("  one name on a bad network: settled %d times of 200\n", settled);
        CHECK(settled >= 198);
    }

    printf("mdns: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
