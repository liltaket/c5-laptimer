// What the base station keeps for its pilots (common/kept.cpp): the requests,
// when it is saved, and a power cut at every moment of a save.
#include <stdio.h>
#include <string.h>

#include <map>
#include <string>
#include <vector>

#include "kept.h"

static int checks = 0, fails = 0;
#define CHECK(c)                                                                       \
    do {                                                                               \
        ++checks;                                                                      \
        if (!(c)) {                                                                    \
            ++fails;                                                                   \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                        \
        }                                                                              \
    } while (0)

namespace {

using kept::Kept;

// A write only clears bits. The power goes in the middle of operation cutAt: half of it is done, and nothing after it.
struct Flash : laps::Flash {
    std::vector<uint8_t> mem = std::vector<uint8_t>(2 * kept::kCopySize, 0xFF);
    int ops = 0, cutAt = -1, cutBytes = -1, erases = 0, writes = 0;
    bool badRead = false, badWrite = false, badErase = false;
    bool off() const { return cutAt >= 0 && ops > cutAt; }
    uint32_t size() const override { return mem.size(); }
    bool read(uint32_t at, void* out, size_t n) override {
        if (badRead || off() || at + n > mem.size()) return false;
        memcpy(out, &mem[at], n);
        return true;
    }
    bool write(uint32_t at, const void* p, size_t n) override {
        if (off() || at + n > mem.size()) return false;
        ++writes;
        const bool cut = ops++ == cutAt;
        for (size_t i = 0; i < (cut && cutBytes >= 0 ? cutBytes : cut || badWrite ? n / 2 : n); ++i) mem[at + i] &= static_cast<const uint8_t*>(p)[i];
        return !cut;
    }
    bool erase(uint32_t at) override {
        if (off() || at % laps::kBlock || at >= mem.size() || badErase) return false;
        ++erases;
        const bool cut = ops++ == cutAt;
        memset(&mem[at], 0xFF, cut ? laps::kBlock / 2 : laps::kBlock);
        return !cut;
    }
};

struct Station {
    Kept k;
    char out[kept::kHeadLen];
    uint32_t now = 1000;
    bool begin(Flash& f, uint32_t run = 0x11, uint32_t store = 0x22) { return k.begin(&f, run, store); }
    std::string store() {
        k.head(out);
        return std::string(out).substr(10, 8);
    }
    int post(const std::string& body, const std::string& to, const char* read = "") {
        std::vector<uint8_t> work(k.workFor(body.data(), body.size()));   // exactly: the sanitizer sees a byte more
        std::vector<char> b(body.begin(), body.end());
        return k.change(to.c_str(), b.data(), b.size(), work.data(), now, out, read);
    }
    int post(const std::string& body) { return post(body, store()); }
    std::map<std::string, std::string> items() {
        std::map<std::string, std::string> m;
        Kept::Item x;
        for (size_t at = 0; k.item(&at, &x);) CHECK(m.emplace(std::string(x.key, x.keyLen), std::string(x.value, x.valueLen)).second);
        return m;
    }
    uint32_t revOf(const std::string& key) {
        Kept::Item x;
        for (size_t at = 0; k.item(&at, &x);)
            if (key == std::string(x.key, x.keyLen)) return x.rev;
        return 0;
    }
    bool has(const char* text) {
        k.head(out);
        return strstr(out, text);
    }
    void run(uint32_t ms, bool may = true) {
        for (uint32_t end = now + ms; now < end; now += 100) k.tick(now, may);
    }
};
using Items = std::map<std::string, std::string>;

void requests() {
    Flash f;
    Station s;
    CHECK(s.begin(f));
    CHECK(s.has("\"store\":\"00000022\",\"tag\":\"00000011-0\",\"rev\":0,\"from\":0,\"used\":0,\"max\":12000,\"saved\":true,\"error\":null}"));
    CHECK(s.items().empty());
    CHECK(s.post("p/a\t{\"name\":\"Åsa\"}\nseat/0\t\"a\"\n") == 200);
    CHECK(!strncmp(s.out, "{\"ok\":true,\"store\":\"00000022\",\"tag\":\"00000011-1\"", 45));
    CHECK((s.items() == Items{{"p/a", "{\"name\":\"Åsa\"}"}, {"seat/0", "\"a\""}}));
    // Different keys never touch each other, and the last write of one stands.
    CHECK(s.post("seat/1\t\"b\"") == 200 && s.post("seat/0\t\"c\"") == 200);
    CHECK(s.revOf("p/a") == 1 && s.revOf("seat/1") == 2 && s.revOf("seat/0") == 3);
    CHECK(s.items()["seat/0"] == "\"c\"" && s.items().size() == 3);
    // The same again, or nothing to take away: no change.
    CHECK(s.post("seat/0\t\"c\"\nnone\t\n\n") == 200 && strstr(s.out, "\"was\":\"00000011-3\"}") && s.has("-3\""));
    CHECK(s.post("seat/0\t") == 200 && strstr(s.out, "\"was\":\"00000011-3\"}") && s.has("-4\"") && !s.items().count("seat/0"));
    // Who says what it has read must have read the last change, of whatever key; who says nothing is taken.
    CHECK(s.post("seat/2\t1", "00000022", "00000011-3") == 409 && !strcmp(s.out, "{\"ok\":false,\"error\":\"changed since it was read\",\"tag\":\"00000011-4\"}"));
    CHECK(s.post("seat/2\t1", "00000022", "00000012-4") == 409 && !s.items().count("seat/2") && s.has("-4\""));
    CHECK(s.post("none\t", "00000022", "00000011-4") == 200 && s.has("-4\""));
    // One bad line, and none is taken.
    const Items before = s.items();
    for (const char* bad : {"x\t1\ny", "x\t1\n\t2", "x\t1\ny z\t2", "x\t1\ny\t2\x01", "x\t1\ny\t2\t3", "x\t1\nåsa\t2"}) CHECK(s.post(bad) == 400);
    CHECK(s.post("x\t1\n" + std::string(41, 'k') + "\t2") == 400);
    CHECK(s.post("x\t1\nk\t" + std::string(2001, '1')) == 400);
    CHECK(s.post("x\t1", "00000023") == 409 && strstr(s.out, "\"store\":\"00000022\",\"rev\":4"));
    CHECK(s.post("x\t1", "") == 409);
    CHECK(s.items() == before && s.has("-4\""));
    // The keys that the page has.
    for (const char* key : {"p/k3f9a2xq", "p/0a1b2c3d-1111-4222-8333-444455556666", "p/pilot-1766500000000-7", "seat/7", "round/12.32", "call/time", "heats"})
        CHECK(s.post(std::string(key) + "\t1") == 200 && s.items().count(key) && s.post(std::string(key) + "\t") == 200);
    CHECK(s.post(std::string(40, 'k') + "\t" + std::string(2000, '1')) == 200);
}

void room() {
    Flash f;
    Station s;
    s.begin(f);
    const std::string v(1992, '1');   // 2,000 less the head; with a key of 2 letters 2,002
    std::string all;
    for (int i = 0; i < 5; ++i) all += "k" + std::to_string(i) + "\t" + v + "\n";
    CHECK(s.post(all) == 200 && s.has("\"used\":10010,"));
    CHECK(s.post("a\t1\nk5\t" + v) == 413 && strstr(s.out, "\"error\":\"no room\",\"over\":22}"));
    CHECK(!s.items().count("a"));
    CHECK(s.post("k5\t" + std::string(1980, '1')) == 200 && s.has("\"used\":12000,"));
    CHECK(s.post("a\t1") == 413);
    // Room made in the same request counts, whatever the order.
    CHECK(s.post("a\t1\nk0\t") == 200 && s.items().count("a"));
    CHECK(s.post(std::string(kept::kMaxBody + 1, '\n')) == 413);
    Station t;
    Flash g;
    t.begin(g);
    std::string many;
    for (int i = 0; i < 250; ++i) many += "i" + std::to_string(i) + "\t1\n";
    CHECK(t.post(many) == 200 && t.items().size() == 250);
    CHECK(t.post("more\t1") == 413 && t.post("i0\t2") == 200);
}

void ownCode() {
    Flash f;
    Station s;
    s.begin(f);
    Kept::Item x;
    CHECK(!s.k.get("course", &x) && !s.k.set("course", nullptr, s.now) && s.has("-0\""));
    s.post("a\t1");
    CHECK(!s.k.set("course", "{\"v\":1}", s.now) && s.has("-2\"") && s.has("\"saved\":false"));
    CHECK(s.k.get("course", &x) && std::string(x.value, x.valueLen) == "{\"v\":1}" && x.rev == 2);
    CHECK(!s.k.get("cours", &x) && !s.k.get("course1", &x));
    CHECK(!s.k.set("course", "{\"v\":1}", s.now) && s.has("-2\""));   // the same: no change
    // Pages read it, and write it neither alone nor among others.
    CHECK(s.items().count("course") && s.post("b\t1\ncourse\t{}") == 400 && s.post("course\t") == 400 && !s.items().count("b"));
    CHECK(s.k.set("no key", "1", s.now) && s.k.set("x", "a\tb", s.now) && s.k.set("x", std::string(2001, '1').c_str(), s.now));
    s.run(8000);
    Station t;
    CHECK(t.begin(f) && t.k.get("course", &x) && x.rev == 2);
    CHECK(!t.k.set("course", "", t.now) && !t.k.get("course", &x) && t.has("-3\""));
    // To the last byte.
    for (int i = 0; i < 5; ++i) CHECK(!t.k.set(("k" + std::to_string(i)).c_str(), std::string(1992, '1').c_str(), t.now));
    CHECK(t.has("\"used\":10020,"));
    CHECK(t.k.set("k5", std::string(1971, '1').c_str(), t.now) && !t.k.set("k5", std::string(1970, '1').c_str(), t.now));
    CHECK(t.has("\"used\":12000,") && t.k.set("z", "1", t.now) && t.k.set("k5", std::string(1971, '1').c_str(), t.now) && !t.k.set("k5", std::string(1970, '2').c_str(), t.now));
    CHECK(t.items().size() == 7);
}

void saving() {
    Flash f;
    Station s;
    s.begin(f);
    s.run(1000);
    CHECK(f.writes == 0 && f.erases == 0);   // new, and nothing to keep
    s.post("a\t1");
    CHECK(s.has("\"saved\":false"));
    s.run(4900);
    CHECK(f.writes == 0);   // it waits for calm
    s.post("a\t2");
    s.run(4900);
    CHECK(f.writes == 0);
    s.run(300);
    CHECK(f.writes == 2 && s.has("\"saved\":true"));
    s.run(60000);
    CHECK(f.writes == 2 && f.erases == 0);   // the other copy was blank from the start
    // A change every second does not put it off for ever.
    for (int i = 0; i < 59; ++i) s.post("a\t" + std::to_string(10 + i)), s.run(1000);
    CHECK(f.writes == 2);
    for (int i = 0; i < 3; ++i) s.post("a\t" + std::to_string(80 + i)), s.run(1000);
    CHECK(f.writes == 4);
    s.run(10000);
    CHECK(f.writes == 6 && f.erases == 2);   // the older copy is erased after each save, ahead of the next, where it is not blank
    // Not while the cores may not stop, however long.
    s.post("a\t3");
    s.run(600000, false);
    CHECK(f.writes == 6 && s.has("\"saved\":false"));
    s.run(100);
    CHECK(f.writes == 8 && s.has("\"saved\":true"));

    Station t;
    CHECK(t.begin(f, 0x33, 0x44));
    CHECK(t.store() == "00000022" && (t.items() == Items{{"a", "3"}}));
    CHECK(t.has("\"tag\":\"00000033-") && t.k.works());
    const uint32_t rev = t.revOf("a");
    CHECK(t.has(("\"from\":" + std::to_string(rev) + ",").c_str()));
}

// The power goes at each operation of an erase ahead and two saves. What is there after it is one of the lists that were, whole,
// never an older one than was said to be saved, and it can be changed and saved again.
void powerCuts() {
    int cuts = 0;
    for (int cut = 0;; ++cut) {
        Flash f;
        Station s;
        s.begin(f);
        std::vector<Items> were = {s.items()};
        size_t saved = 0;
        f.cutAt = cut;
        for (int round = 0; round < 4; ++round) {
            std::string body;
            for (int i = 0; i < 5; ++i) body += "k" + std::to_string(i) + "\t" + std::string(1500 + 100 * round, char('a' + round)) + "\n";
            s.post(body);
            were.push_back(s.items());
            s.run(8000);
            if (s.has("\"saved\":true")) saved = were.size() - 1;
        }
        const bool done = !f.off();
        f.cutAt = -1;
        Station t;
        CHECK(t.begin(f, 0x33, 0x44));
        size_t at = 0;
        while (at < were.size() && were[at] != t.items()) ++at;
        CHECK(at < were.size() && at >= saved);
        CHECK(at ? t.store() == "00000022" : t.store() == "00000044");
        CHECK(t.post("after\t1") == 200);
        t.run(20000);
        CHECK(t.has("\"saved\":true"));
        Station u;
        CHECK(u.begin(f, 0x55, 0x66) && u.items() == t.items() && u.store() == t.store());
        if (done) break;
        ++cuts;
    }
    CHECK(cuts == 15);   // four saves of two writes, and the seven blocks erased ahead after three of them
}

constexpr size_t kHead = 28;

// The head as a version writes it, its own checksum with it.
void headVersion(Flash& f, uint8_t version) {
    f.mem[4] = version;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < kHead - 4; ++i) h = (h ^ f.mem[i]) * 16777619u;
    for (size_t i = 0; i < 4; ++i) f.mem[kHead - 4 + i] = h >> 8 * i;
}

// The power goes inside the write of a head, after any of its bytes, or leaves any bit of it as it was erased.
void tornHeads() {
    for (size_t n = 0; n < kHead + kHead * 8; ++n) {
        Flash f;
        Station s;
        s.begin(f);
        s.post("a\t1");
        s.run(8000);   // the first copy; the second one's writes are the items and then the head
        s.post("a\t2");
        f.cutAt = f.ops + 1, f.cutBytes = n < kHead ? n : kHead;
        s.run(8000);
        f.cutAt = -1;
        bool whole = false;
        if (n >= kHead) {
            uint8_t& b = f.mem[kept::kCopySize + (n - kHead) / 8];
            const uint8_t was = b;
            b |= 1 << (n - kHead) % 8;
            whole = b == was;
        }
        Station t;
        CHECK(t.begin(f, 0x33, 0x44) && t.store() == "00000022");
        CHECK((t.items() == Items{{"a", whole ? "2" : "1"}}));
        // And the torn one is written anew.
        t.post("a\t3");
        t.run(20000);
        Station u;
        CHECK(t.has("\"saved\":true") && u.begin(f, 0x55, 0x66) && u.items() == t.items());
    }
}

// A restart that the dongle orders itself loses nothing, also with a copy that is not blank.
void ordered() {
    Flash f;
    for (int i = 0; i < 5; ++i) {
        Station s;
        CHECK(s.begin(f));
        s.k.beforeRestart();   // nothing new: nothing written
        CHECK(f.writes == 2 * i);
        s.post("a\t" + std::to_string(i));
        s.k.beforeRestart();
        CHECK(s.has("\"saved\":true") && f.writes == 2 * i + 2);
        Station t;
        CHECK(t.begin(f) && (t.items() == Items{{"a", std::to_string(i)}}));
    }
    Station none;
    none.k.begin(nullptr, 1, 2);
    none.k.beforeRestart();
}

void trouble() {
    // A list that cannot be read is not taken for none, and nor is a later version's.
    Flash f;
    Station s;
    s.begin(f);
    s.post("a\t1");
    s.run(8000);
    const std::vector<uint8_t> mem = f.mem;
    f.badRead = true;
    Station t;
    CHECK(!t.begin(f) && !t.k.works());
    CHECK(t.post("a\t2", "00000022") == 503);
    t.run(70000);
    f.badRead = false;
    headVersion(f, 2);
    const std::vector<uint8_t> later = f.mem;
    CHECK(!t.begin(f));
    t.run(70000);
    CHECK(f.mem == later);
    headVersion(f, 1);
    CHECK(f.mem == mem);
    CHECK(t.begin(f) && t.items() == s.items());
    // A sound recording was there before.
    Flash g;
    for (size_t i = 0; i < g.mem.size(); ++i) g.mem[i] = i * 37 >> 3;
    Station u;
    CHECK(u.begin(g) && u.items().empty() && u.post("a\t1") == 200);
    u.run(8000);
    CHECK(u.has("\"saved\":true") && (Station{}.begin(g)));
    // Flash that fails says so, is not worn out by trying, and is used again when it works.
    Flash h;
    Station v;
    v.begin(h);
    h.badWrite = true;
    v.post("a\t1");
    v.run(30000);
    CHECK(v.has("\"saved\":false,\"error\":\"the dongle could not") && h.writes <= 3 && v.items().size() == 1);
    h.badWrite = false;
    v.run(20000);
    CHECK(v.has("\"saved\":true,\"error\":null"));
    CHECK(!Station{}.k.begin(nullptr, 1, 2));
}

}  // namespace

// All zero before begin(), so that its 12 kB are cleared at start and not kept in the image.
static Kept untouched;
static void takesNoFlash() {
    static const uint8_t none[sizeof untouched] = {};
    CHECK(!memcmp(&untouched, none, sizeof none));
}

int main() {
    takesNoFlash();
    requests();
    room();
    ownCode();
    saving();
    powerCuts();
    tornHeads();
    ordered();
    trouble();
    printf("test_kept: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
