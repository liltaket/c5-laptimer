// What pilots' radios say of their channel (common/radio_ear.cpp): whole
// packets, and everything that can be wrong with one; the count and the notes
// of them (common/ear_news.cpp); and when it listens (common/radio_turns.h).
#include <stdio.h>
#include <string.h>

#include <random>
#include <string>
#include <vector>

#include "ear_news.h"
#include "made_up_radios/src/made_up_radios.h"
#include "msp.h"
#include "radio_ear.h"
#include "radio_turns.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace radioEar;
using Bytes = std::vector<uint8_t>;

static const uint8_t kPilot[6] = {0x0A, 1, 2, 3, 4, 5};   // no radio's: this file only

// The frame around a message, from ESP-IDF's guide to ESP-NOW.
static Bytes frame(const Bytes& body, const uint8_t* from = kPilot, uint16_t order = 0x120, bool again = false, uint8_t version = 1) {
    Bytes f = {0xD0, (uint8_t)(again ? 8 : 0), 0x3A, 1};
    f.insert(f.end(), from, from + 6);
    f.insert(f.end(), from, from + 6);
    f.insert(f.end(), 6, 0xFF);
    f.insert(f.end(), {(uint8_t)order, (uint8_t)(order >> 8), 127, 0x18, 0xFE, 0x34, 9, 8, 7, 6});
    f.insert(f.end(), {221, (uint8_t)(5 + body.size()), 0x18, 0xFE, 0x34, 4, version});
    f.insert(f.end(), body.begin(), body.end());
    return f;
}
constexpr size_t kBody = 39;   // where the message begins in it

static Bytes packet(uint16_t function, const Bytes& payload) {
    Bytes p(payload.size() + msp::kAround);
    CHECK(msp::put(function, payload.data(), payload.size(), p.data(), p.size()) == p.size());
    return p;
}
static Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
// A copy of exactly its size, so that a read past the end is seen.
static What hear(const Bytes& f, Heard* h) {
    std::vector<uint8_t> exact(f);
    exact.shrink_to_fit();
    return read(exact.data(), exact.size(), h);
}
static What hear(const Bytes& f) {
    Heard h;
    return hear(f, &h);
}

static void whole() {
    CHECK(msp::crc((const uint8_t*)"123456789", 9) == 0xBC);   // the published check value of CRC-8/DVB-S2
    const Bytes r3 = {'$', 'X', '<', 0, 89, 0, 2, 0, 34, 0, 0xD6};
    Bytes made = packet(kSetChannel, {34, 0});
    CHECK(made == r3);
    Heard h;
    for (uint8_t version : {1, 2}) {
        CHECK(hear(frame(made, kPilot, 0x4560, false, version), &h) == What::Channel);
        CHECK(h.channel == 34 && h.order == 0x4560 && !h.again && !memcmp(h.from, kPilot, 6));
    }
    CHECK(hear(frame(made, kPilot, 7, true), &h) == What::Channel && h.again);
    // More after the channel, and other packets around it.
    Bytes f = frame(packet(0x0301, {}) + packet(kSetChannel, {7, 0, 2, 3}) + packet(0xB6, {4}));
    CHECK(hear(f, &h) == What::Channel && h.channel == 7);
    for (unsigned c = 0; c < 256; ++c) {
        What w = hear(frame(packet(kSetChannel, {(uint8_t)c, 0})), &h);
        CHECK(w == (c < kChannels ? What::Channel : What::Damaged));
        CHECK(c >= kChannels || h.channel == c);
    }
    // Any greater number, as a frequency would be, is no channel.
    for (unsigned number = kChannels; number < 65536; ++number) CHECK(hear(frame(packet(kSetChannel, {(uint8_t)number, (uint8_t)(number >> 8)}))) == What::Damaged);
}

static void others() {
    const Bytes good = frame(packet(kSetChannel, {34, 0}));
    auto with = [&](size_t at, uint8_t value) { Bytes f = good; f[at] = value; return f; };
    CHECK(hear(with(0, 0x80)) == What::NotEspNow);                    // a beacon
    CHECK(hear(with(24, 4)) == What::NotEspNow);                      // another action
    CHECK(hear(with(26, 0)) == What::NotEspNow);                      // another maker's
    CHECK(hear(with(1, 0x40)) == What::Other);                        // sealed
    CHECK(hear(with(9, 6)) == What::Other);                           // to somebody else
    Bytes all = good;
    memset(&all[4], 0xFF, 6);
    CHECK(hear(all) == What::Other);                                  // to everybody
    memset(&all[10], 0xFF, 6);
    CHECK(hear(all) == What::Other);                                  // from everybody
    CHECK(hear(frame(packet(0xB6, {4}))) == What::Other);             // lap times for goggles
    CHECK(hear(frame(packet(kSetChannel + 256, {34, 0}))) == What::Other);
    CHECK(hear({}) == What::NotEspNow);
}

static void damaged() {
    const Bytes body = packet(kSetChannel, {34, 0, 1, 2}), good = frame(body);
    auto with = [&](size_t at, uint8_t value) { Bytes f = good; f[at] = value; return f; };
    CHECK(hear(frame({})) == What::Damaged);
    CHECK(hear(frame(packet(kSetChannel, {}))) == What::Damaged);     // no channel in it
    CHECK(hear(frame(packet(kSetChannel, {34}))) == What::Damaged);   // half of one
    CHECK(hear(frame(body + body)) == What::Damaged);                 // two at once
    CHECK(hear(frame(body + Bytes{0})) == What::Damaged);             // something after it
    CHECK(hear(frame(Bytes{'$'} + body)) == What::Damaged);
    CHECK(hear(good + Bytes{0}) == What::Damaged);                    // longer than it says
    CHECK(hear(with(32, 220)) == What::Damaged);                      // another element
    CHECK(hear(with(37, 5)) == What::Damaged);                        // not ESP-NOW data
    CHECK(hear(with(38, 0x12)) == What::Damaged);                     // the first piece of a long one
    // The element says it is of any other length than it is.
    for (unsigned length = 0; length < 256; ++length) CHECK(hear(with(33, (uint8_t)length)) == (length == good[33] ? What::Channel : What::Damaged));
    // Cut anywhere, with the length as it was and with one that fits.
    for (size_t n = 0; n < good.size(); ++n) {
        Bytes cut(good.begin(), good.begin() + (long)n);
        CHECK(hear(cut) == (n < 32 ? What::NotEspNow : What::Damaged));
        if (n < kBody) continue;
        cut[33] = (uint8_t)(n - 34);
        CHECK(hear(cut) == What::Damaged);
    }
    // Any one bit, and any two in the message.
    for (size_t bit = 0; bit < good.size() * 8; ++bit) {
        Bytes f = good;
        f[bit / 8] ^= (uint8_t)(1 << bit % 8);
        Heard h;
        What w = hear(f, &h);
        CHECK(w != What::Channel || (bit < kBody * 8 && h.channel == 34));
        if (bit < kBody * 8) continue;
        CHECK(w == What::Damaged);
        for (size_t two = bit + 1; two < good.size() * 8; ++two) {
            Bytes g = f;
            g[two / 8] ^= (uint8_t)(1 << two % 8);
            CHECK(hear(g) == What::Damaged);
        }
    }
}

// Anything at all: nothing is read past the end, and a channel is always one.
static void anything() {
    std::mt19937 random(1);
    unsigned channels = 0;
    for (int i = 0; i < 300000; ++i) {
        Bytes body;
        for (unsigned k = random() % 3; k; --k) {
            Bytes payload(random() % 12);
            for (uint8_t& b : payload) b = (uint8_t)(random() % 3 ? 0 : random() % 64);
            body = body + packet(random() % 2 ? kSetChannel : (uint16_t)random(), payload);
        }
        Bytes f = frame(body);
        for (unsigned k = random() % 4; k; --k) f[random() % f.size()] = (uint8_t)random();
        if (random() % 8 == 0) f.resize(random() % (f.size() + 1));
        Heard h;
        if (hear(f, &h) != What::Channel) continue;
        ++channels;
        CHECK(h.channel < kChannels);
    }
    CHECK(channels > 1000);
    for (int i = 0; i < 300000; ++i) {
        Bytes f(random() % 80);
        for (uint8_t& b : f) b = (uint8_t)random();
        CHECK(hear(f) == What::NotEspNow);
    }
}

static void madeUpOnes() {
    for (unsigned r = 0; r < madeUp::kRadios; ++r) {
        uint8_t uid[6];
        madeUp::uid(r, uid);
        CHECK((uid[0] & 3) == 2);   // one sender, and given out by nobody
        CHECK(uid[5] == madeUp::kFirst[5] + r && !memcmp(uid, madeUp::kFirst, 5));
    }
}

static Bytes madeUpFrame(unsigned radio, uint16_t number, uint16_t order, bool again = false) {
    uint8_t uid[6];
    Bytes body(madeUp::kMessage);
    madeUp::uid(radio, uid);
    madeUp::message(radio, number, body.data());
    return frame(body, uid, order, again);
}

// The base station's count and notes of the words.
struct Hears {
    News news;
    uint32_t now = 1000;
    uint16_t order = 0;
    who::View view;
    uint32_t readMs = 0, offset = 400;
    uint32_t start = 7;
    void pilots(const std::vector<Bytes>& uids) {
        uint8_t all[News::kPilots][6];
        for (size_t i = 0; i < uids.size(); ++i) memcpy(all[i], uids[i].data(), 6);
        news.pilots(all, (unsigned)uids.size());
    }
    // One packet, sent so many times, of which the first ones are not heard.
    void packet(const uint8_t* uid, uint16_t function, const Bytes& payload, unsigned sent = 1, unsigned missed = 0) {
        order = (uint16_t)(order + 16);
        for (unsigned k = missed; k < sent; ++k) {
            const Bytes f = frame(::packet(function, payload), uid, order, k > 0);
            news.take(f.data(), f.size(), -40, 11, now);
        }
    }
    void word(const uint8_t* uid, uint8_t channel) {
        for (int k = 0; k < 3; ++k) packet(uid, kSetChannel, {channel, 0}), now += 500;
    }
    // Whom the timer hears now: {mhz, seconds ago, since}.
    void hears(const std::vector<who::View::Item>& items) {
        view = {};
        for (const auto& h : items) view.items[view.count++] = h;
        readMs = now;
        follow();
    }
    void follow() {
        const News::Timer t = {start, offset, &view, readMs};
        news.follow(&t, now);
    }
    std::string json() const {
        char out[News::kJsonCap];
        return std::string(out, news.json(out, sizeof out));
    }
    void says(const std::string& want, int line) const {
        const std::string all = json();
        ++checks;
        if (all.find(want) == std::string::npos) ++fails, printf("FAIL %s:%d: no %s\n   in %s\n", __FILE__, line, want.c_str(), all.c_str());
    }
};
#define SAYS(h, want) (h).says(want, __LINE__)
static const uint8_t kStranger[6] = {0x0A, 1, 2, 3, 4, 6}, kSecond[6] = {0x0A, 9, 9, 9, 9, 9};
static Bytes uidOf(const uint8_t* u) { return Bytes(u, u + 6); }
constexpr uint8_t kR1 = 32, kR4 = 35, kF4 = 27;

static void counting() {
    Hears h;
    CHECK(h.json() == "\"packets\":0,\"first\":0,\"other\":0,\"strangers\":0,\"damaged\":0,\"words\":[]");
    h.packet(kPilot, kSetChannel, {kR1, 0});   // nobody is known yet
    SAYS(h, "\"packets\":0,\"first\":0,\"other\":0,\"strangers\":1,");
    h.pilots({uidOf(kSecond), uidOf(kPilot)});
    h.word(kStranger, kF4);
    SAYS(h, "\"strangers\":4,\"damaged\":0,\"words\":[]");   // never which channel
    h.word(kPilot, kR4);
    SAYS(h, "\"packets\":3,\"first\":3,");
    SAYS(h, "\"words\":[{\"mhz\":5769,\"was\":null,\"packets\":3,\"ms\":2500,\"timer_ms\":null,\"came\":null,\"left\":null,\"dbm\":-40,\"rate\":11}]");
    // Sent again and again, heard late, and what else a radio says.
    h.packet(kPilot, kSetChannel, {kR4, 0}, 28, 3);
    h.packet(kPilot, 0x0301, {}, 3);
    h.packet(kStranger, 0x0301, {}, 3);
    SAYS(h, "\"packets\":4,\"first\":3,\"other\":1,\"strangers\":4,");
    SAYS(h, "\"packets\":4,\"ms\":2500,");   // the same word
    Bytes broken = frame(packet(kSetChannel, {kR1, 0}), kPilot, h.order += 16);
    broken.back() ^= 1;
    for (int k = 0; k < 2; ++k) h.news.take(broken.data(), broken.size(), -40, 11, h.now);
    const Bytes beacon(60, 0x80);
    h.news.take(beacon.data(), beacon.size(), -40, 11, h.now);
    SAYS(h, "\"damaged\":1,");
    // Another channel at once is another word; the same one after a while too.
    h.word(kPilot, kR1);
    SAYS(h, "{\"mhz\":5658,\"was\":5769,\"packets\":3,\"ms\":4000,");
    h.now += News::kOneWordMs;
    h.word(kPilot, kR1);
    SAYS(h, "{\"mhz\":5658,\"was\":5658,\"packets\":3,\"ms\":10500,");
    // Two pilots who speak at once each have their own.
    for (int k = 0; k < 3; ++k) h.packet(kPilot, kSetChannel, {kF4, 0}), h.packet(kSecond, kSetChannel, {kR4, 0}), h.now += 500;
    SAYS(h, "{\"mhz\":5800,\"was\":5658,\"packets\":3,\"ms\":12000,");
    SAYS(h, "{\"mhz\":5769,\"was\":null,\"packets\":3,\"ms\":12000,");
    // One who gets goggles does not make the others new; one who loses them is a stranger.
    const uint8_t third[6] = {0x0A, 7, 7, 7, 7, 7};
    h.pilots({uidOf(third), uidOf(kPilot)});
    h.word(kPilot, kF4);
    SAYS(h, "{\"mhz\":5800,\"was\":5658,\"packets\":6,\"ms\":12000,");
    h.word(kSecond, kR1);
    SAYS(h, "\"strangers\":7,");
    // Nobody can read out of it whose they are.
    for (const char* bad : {"uid", "0A", "from", "pilot", "name", "id"}) CHECK(h.json().find(bad) == std::string::npos);
    h.pilots({});
    h.word(kPilot, kR1);
    SAYS(h, "\"strangers\":10,");
}

// A radio's number for a channel as the frequency that the page and the timer use.
static void frequencies() {
    const uint16_t mhz[kChannels] = {5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725,    // A
                                     5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866,    // B
                                     5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945,    // E
                                     5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880,    // F
                                     5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917,    // R
                                     5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621};   // L
    for (uint8_t channel = 0; channel < kChannels; ++channel) {
        Hears h;
        h.pilots({uidOf(kPilot)});
        h.word(kPilot, channel);
        SAYS(h, "[{\"mhz\":" + std::to_string(mhz[channel]) + ",");
    }
}

// Beside a word: when the timer first heard somebody there, and last on the channel before.
static void beside() {
    Hears h;
    h.pilots({uidOf(kPilot)});
    h.word(kPilot, kR4);
    h.now = 100000;
    h.hears({{5771, 30, 0, 5000}});
    h.word(kPilot, kR1);   // at 100000, 99600 on the timer's clock
    h.follow();
    SAYS(h, "\"ms\":100000,\"timer_ms\":99600,\"came\":null,\"left\":99600,");   // the list is from 100000: nothing newer is known
    h.now = 104000;
    h.hears({{5771, 30, 1, 5000}, {5656, 30, 0, 102300}});
    SAYS(h, "\"came\":102300,\"left\":102600,");
    h.now = 124000;   // the same list again later: ago counts from when it was read
    h.hears({{5771, 30, 21, 5000}, {5656, 30, 0, 102300}});
    SAYS(h, "\"came\":102300,\"left\":102600,");
    h.now = 125000;
    h.follow();
    SAYS(h, "\"came\":102300,\"left\":102600,");
    // Somebody else on it much later is not this word's.
    h.now = 100000 + News::kFollowMs + 1;
    h.hears({{5769, 30, 0, 215000}});
    SAYS(h, "\"came\":102300,\"left\":102600,");

    // The timer starts anew, or another is in use: its clock is another. Nothing more is noted.
    Hears r;
    r.pilots({uidOf(kPilot)});
    r.word(kPilot, kR4), r.now += 10000, r.word(kPilot, kR1);
    r.follow();
    r.start = 8, r.offset = 9000;
    r.hears({{5658, 30, 0, 10}});
    r.start = 7;
    r.follow();
    SAYS(r, "{\"mhz\":5658,\"was\":5769,\"packets\":3,\"ms\":12500,\"timer_ms\":12100,\"came\":null,\"left\":null,");
    // No timer when it was said, and one soon after.
    Hears l;
    l.pilots({uidOf(kPilot)});
    l.word(kPilot, kR4);
    l.news.follow(nullptr, l.now);
    SAYS(l, "\"timer_ms\":null,");
    l.hears({{5769, 30, 0, 1500}});
    SAYS(l, "\"timer_ms\":600,\"came\":1500,\"left\":null,");
    l.news.follow(nullptr, l.now);
    SAYS(l, "\"timer_ms\":600,\"came\":1500,");
}

static void newestStay() {
    Hears h;
    h.pilots({uidOf(kPilot)});
    h.now = 4294000000;   // the longest numbers there are, and over the clock's end
    for (uint8_t c = 0; c < 20; ++c) h.word(kPilot, c), h.follow();
    const std::string all = h.json();
    size_t words = 0;
    for (size_t at = 0; (at = all.find("{\"mhz\"", at)) != std::string::npos; ++at) ++words;
    CHECK(words == News::kWords && all.size() < News::kJsonCap);
    CHECK(all.find("[{\"mhz\":5809,") != std::string::npos);                       // B5, the oldest left of them
    CHECK(all.rfind("{\"mhz\":5645,\"was\":5665,\"packets\":3,") > all.size() - 200);   // E4, the newest
    char out[News::kJsonCap];
    CHECK(h.news.json(out, all.size()) == 0 && h.news.json(out, all.size() + 1) == all.size());
}

// The made-up ones of the board, as pilots' radios: with packets lost at random it gives the true shares.
static void shares() {
    std::mt19937 random(2);
    Hears h;
    std::vector<Bytes> uids(madeUp::kRadios, Bytes(6));
    for (unsigned r = 0; r < madeUp::kRadios; ++r) madeUp::uid(r, uids[r].data());
    h.pilots(uids);
    unsigned packets = 0, first = 0;
    for (unsigned i = 0; i < 4000; ++i)
        for (unsigned t = 0; t < madeUp::kTimes; ++t) {
            h.order = (uint16_t)(h.order + 16);
            bool heard = false;
            for (int again = 0; again < 4; ++again) {
                if (random() % 100 < 60) continue;
                const Bytes f = madeUpFrame(i % 8, (uint16_t)(i / 8), h.order, again);
                h.news.take(f.data(), f.size(), -40, 11, h.now);
                if (!heard) first += !again;
                heard = true;
            }
            packets += heard;
            h.now += 300;
        }
    SAYS(h, "\"packets\":" + std::to_string(packets) + ",\"first\":" + std::to_string(first) + ",\"other\":0,\"strangers\":0,");
}

// When the radio is on and when it listens, in every order that the pilots,
// the simulator, the choice and a radio that will not start can come.
static void turns() {
    std::mt19937 random(3);
    struct Radio {
        bool is = false, starts = true, was = false;
        bool listening = false;
        unsigned sent = 0, starts_ = 0;
        void turn(bool wanted) {
            if (wanted == was) return;
            was = wanted;
            CHECK(!listening);            // neither started nor stopped under it
            is = wanted && starts;
            starts_ += is;
        }
        bool on() const { return is; }
        void send() { sent += is; }
    };
    struct Ear {
        Radio& radio;
        bool was = false;
        void turn(bool wanted) {
            if (wanted == was) return;
            was = wanted;
            CHECK(radio.is);              // each asks something of a radio that is on
            radio.listening = wanted;
        }
    };
    Radio radio;
    Ear ear{radio};
    unsigned both = 0;
    bool goggles = false, simulator = false, wanted = true;
    for (int i = 0; i < 100000; ++i) {
        switch (random() % 6) {
        case 0: goggles = !goggles; break;
        case 1: simulator = !simulator; break;
        case 2: wanted = !wanted; break;
        case 3: if (!radio.was) radio.starts = random() % 4; break;
        default: break;   // nothing has changed
        }
        followRadio(goggles, simulator, wanted, radio, ear);
        const bool on = goggles && !simulator && radio.starts;
        CHECK(radio.is == on && radio.listening == (on && wanted));
        const unsigned sent = radio.sent, starts = radio.starts_;
        radio.send();                     // a text, the clock, a lap time: also while it listens
        CHECK(radio.sent == sent + on);
        followRadio(goggles, simulator, wanted, radio, ear);
        CHECK(radio.starts_ == starts);
        both += radio.listening;
    }
    CHECK(both > 5000);
}

int main() {
    whole();
    others();
    damaged();
    anything();
    madeUpOnes();
    counting();
    frequencies();
    beside();
    newestStay();
    shares();
    turns();
    printf("test_radio_ear: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
