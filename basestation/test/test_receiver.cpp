// The receiver board's whole program (modem/src/) on a virtual board
// (fake_receiver/): as the modem it does what it did before it could follow a
// handset, call for call (receiver_modem.txt); while it follows one it cannot
// transmit; the way into the bootloader, the UID, the UART's speeds; and the
// base station's end of the talk (common/sim_talk.h) with it.
//
//   test_receiver play <seed> <steps>    prints what the modem does; seed 3
//                                        and 90 steps make receiver_modem.txt
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

#include "fake_receiver/receiver_board.h"
#include "handset.h"
#include "sim_frame.h"
#include "sim_talk.h"

using rx::board;

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

constexpr int kTxEn = 10, kReset = 2, kLed = 16;
constexpr uint8_t kLoaderCommand[] = {0xEC, 0x04, 0x32, 0x62, 0x6C, 0x0A};
constexpr char kFollows[] = "c5-gate-modem 7 follows a handset, radio off";

using Bytes = std::vector<uint8_t>;

// ---- the other end of the board's UART, and the handset ----

struct Frame {
    int64_t atNs;   // its first byte
    uint8_t type;
    Bytes data;
    std::string text() const { return std::string(data.begin(), data.end()); }
};

struct Ear {
    uint32_t baud = modem::kBaud;
    modem::Parser parser;
    uint32_t bad = 0;   // broken frames before this parser
    std::vector<Frame> frames;
    std::vector<std::pair<int64_t, uint32_t>> changes;   // of the speed, to come
    void listen() {
        while (!changes.empty() && changes[0].first <= board.now) {
            upTo(changes[0].first);
            baud = changes[0].second;
            bad += parser.badFrames();   // half a frame at the old speed would take the next one's bytes
            parser = modem::Parser();
            changes.erase(changes.begin());
        }
        upTo(board.now);
    }
    void upTo(int64_t ns) {
        uint8_t b;
        int64_t at;
        while (board.fromBoard.hear(ns, baud, &b, &at))
            if (parser.feed(b, (uint32_t)(at / 1000000)))
                frames.push_back({at - (int64_t)((parser.size() + 3) * 1e10 / baud), parser.type(),
                                  Bytes(parser.data(), parser.data() + parser.size())});
    }
    uint32_t badFrames() const { return bad + parser.badFrames(); }
    // As a UART does whose sender waits until its last byte is out.
    void change(uint32_t to) { changes.push_back({std::max(board.toBoard.freeNs(), board.now), to}); }
    unsigned count(uint8_t type) const {
        return (unsigned)std::count_if(frames.begin(), frames.end(), [=](const Frame& f) { return f.type == type; });
    }
    const Frame* last(uint8_t type) const {
        for (size_t i = frames.size(); i; --i)
            if (frames[i - 1].type == type) return &frames[i - 1];
        static const Frame none{};
        return &none;
    }
    sim::Status status() const {
        sim::Status s;
        const Frame* f = last(sim::kStatus);
        CHECK(sim::decodeStatus(f->data.data(), f->data.size(), &s));
        return s;
    }
};
static Ear ear;

struct Sky {
    Tx tx{elrs::kLora500};
    int64_t zeroNs = 0;
    struct Sent {
        int64_t endNs;
        uint8_t bytes[8];
    };
    std::vector<Sent> sent;   // stick packets
    bool on = false;
    void begin() {
        *this = Sky();
        on = true;
        zeroNs = board.now + 3000000;
        tx.place(rnd() % elrs::kHops, (uint8_t)(rnd() % 64 * 4));
    }
    void upTo(int64_t ns) {
        while (on && zeroNs + (int64_t)(tx.atUs * 1000) < ns) {
            int64_t start = zeroNs + (int64_t)(tx.atUs * 1000);
            if (tx.sends() && start >= board.now) {
                Sent s;
                s.endNs = start + (int64_t)(tx.rate->airUs * 1000 * (1 + tx.ppm / 1e6));
                tx.packet(s.bytes);
                board.packet(elrs::channelHz(tx.hops[tx.hop]), tx.keys.invertIq, start, s.endNs, s.bytes);
                if (elrs::typeOf(s.bytes) == elrs::kStickPacket) sent.push_back(s);
            }
            tx.next();
        }
    }
};
static Sky sky;

static void go(int64_t us) {
    for (int64_t end = board.now + us * 1000; board.now < end;) {
        int64_t to = std::min(end, board.now + 1000000);
        sky.upTo(to + 3000000);
        board.runTo(to);
        ear.listen();
    }
}

static void say(uint8_t type, const Bytes& data = {}) {
    uint8_t frame[modem::kMaxFrame];
    size_t n = modem::encode(type, data.data(), data.size(), frame, sizeof frame);
    CHECK(n);
    board.say(frame, n, ear.baud);
}
static Bytes orderFor(const uint8_t* uid, uint8_t id, uint8_t rate = elrs::kLora500.number) {
    sim::Follow f;
    f.id = id, f.rate = rate;
    memcpy(f.uid, uid, sizeof f.uid);
    Bytes b(sim::kFollowBytes);
    sim::encodeFollow(f, b.data());
    return b;
}
static Bytes speedOf(uint32_t baud) {
    Bytes b(sim::kSpeedBytes);
    sim::encodeSpeed(baud, b.data());
    return b;
}
static Bytes radioOf(uint32_t khz, int8_t dbm = 1) {
    modem::Radio r;
    r.khz = khz, r.dbm = dbm;
    Bytes b(modem::kRadioBytes);
    modem::encodeRadio(r, b.data());
    return b;
}
static Bytes random(size_t n) {
    Bytes b(n);
    for (uint8_t& x : b) x = (uint8_t)rnd();
    return b;
}

static void start() {
    board.fromBoard.clear();
    board.start(rnd());
    board.radio = rx::Radio::Works;
    board.transmitWorks = true;
    board.wrong.clear();
    board.calls.clear();
    board.commands.clear();
    board.txEnHigh = 0;
    board.lost = 0;
    board.codeTimes = 1;
    sky.on = false;
    ear = Ear();
}
// Nothing the program may not do, and no byte from the base station lost.
static bool clean() {
    if (board.wrong.empty() && !board.lost) return true;
    printf("board: %s%zu bytes lost\n", board.wrong.c_str(), board.lost);
    board.wrong.clear();
    return false;
}
static bool silent() { return clean() && board.calls.empty() && !board.txEnHigh && !board.pinHigh(kTxEn); }

static void changeSpeed(uint32_t baud) {
    say(sim::kSpeed, speedOf(baud));
    ear.change(baud);
}
// Into the follow mode, at the faster speed or not.
static void follow(bool fast, uint8_t id = 1) {
    say(sim::kFollow, orderFor(sky.tx.uid, id));
    if (fast) changeSpeed(sim::kFastBaud);
    go(30000);
    board.calls.clear();
    board.txEnHigh = 0;
}
// Flies for so long, with what keeps a faster speed.
static void fly(int64_t us) {
    for (int64_t end = board.now + us * 1000; board.now < end;) {
        if (ear.baud != modem::kBaud) say(sim::kSpeed, speedOf(ear.baud));
        go(std::min<int64_t>((end - board.now) / 1000 + 1, 95000 + rnd() % 7000));
    }
}

// ---- the modem ----

struct Line {
    int64_t ns;
    std::string text;
};
struct Played {
    std::vector<Line> calls, frames;
};

// A made-up time with the base station and a timer. No frame here changes
// the mode, so the program from before there was one can be played too.
static Played play(uint32_t with, unsigned steps) {
    uint32_t before = seed;
    seed = with * 2654435761u | 1;
    board.calls.clear();
    ear.frames.clear();
    int64_t from = board.now;
    static const uint32_t khz[] = {2401000, 2425500, 2450000, 2479000};
    for (unsigned i = 0; i < steps; ++i) {
        unsigned what = rnd() % 16;
        auto heard = [] {
            Bytes b = random(1 + rnd() % (rnd() % 4 ? 40 : 253));
            board.loraPacket(b.data(), b.size(), -20.0f - (float)(rnd() % 230) / 2, (float)(rnd() % 80) / 4 - 10, rnd() % 8);
        };
        if (what < 4) {
            say(modem::kTx, random(rnd() % 6 ? 1 + rnd() % 30 : rnd() % 254));
        } else if (what < 7) {
            heard();
        } else if (what == 7) {   // before what the base station wants
            say(modem::kTx, random(12));
            go(20 + rnd() % 400);
            heard();
        } else if (what == 8) {
            say(modem::kHello);
            say(modem::kTx, random(8));
        } else if (what == 9) {
            Bytes b = random(rnd() % 30);
            board.say(b.data(), b.size(), modem::kBaud);
            go(25000);
        } else if (what == 10) {   // nothing to a modem
            uint8_t uid[6] = {1, 2, 3, 4, 5, 6};
            say(sim::kFollow, orderFor(uid, 3, elrs::kK1000.number));
            say(sim::kFollow, orderFor(uid, 0));
            say(sim::kFollow, random(rnd() % 8));
            say(sim::kSpeed, speedOf(sim::kFastBaud));
            say((uint8_t)(0x20 + rnd() % 64), random(rnd() % 20));
        } else if (what == 11) {
            if (rnd() % 2) say(modem::kConfig, radioOf(2399000));
            else say(modem::kConfig, random(rnd() % 9));
        } else if (what == 12) {
            say(modem::kConfig, radioOf(khz[rnd() % 4], (int8_t)(rnd() % 12 - 10)));
        } else if (what == 13) {
            board.transmitWorks = false;
            say(modem::kTx, random(5));
            go(10000);
            board.transmitWorks = true;
        } else if (what == 14) {   // a frame in two parts, then one that breaks off
            uint8_t frame[16];
            size_t n = modem::encode(modem::kTx, random(9).data(), 9, frame, sizeof frame);
            board.say(frame, 6, modem::kBaud);
            go(9000);
            board.say(frame + 6, n - 6, modem::kBaud);
            board.say(frame, 5, modem::kBaud);
            go(30000);
        } else if (rnd() % 3 == 0) {   // the radio dies, and comes back
            board.radio = rx::Radio::BusyStuck;
            say(modem::kConfig, radioOf(khz[rnd() % 4]));
            go(7000000);
            say(modem::kTx, random(4));
            board.radio = rx::Radio::Works;
            go(9000000);
        } else {
            go(600000 + rnd() % 900000);
        }
        go(500 + rnd() % 30000);
    }
    go(60000);
    Played p;
    for (const auto& c : board.calls) p.calls.push_back({c.atNs - from, c.what});
    for (const Frame& f : ear.frames) {
        std::string t = "> ";
        char two[8];
        snprintf(two, sizeof two, "%02x ", f.type), t += two;
        if (f.type == modem::kInfo) t += f.text();
        else for (uint8_t b : f.data) snprintf(two, sizeof two, "%02x", b), t += two;
        p.frames.push_back({f.atNs - from, t});
    }
    seed = before;
    return p;
}

static std::vector<std::string> written(const Played& p) {
    std::vector<Line> all(p.calls);
    all.insert(all.end(), p.frames.begin(), p.frames.end());
    std::stable_sort(all.begin(), all.end(), [](const Line& a, const Line& b) { return a.ns < b.ns; });
    std::vector<std::string> out;
    for (const Line& l : all) out.push_back(std::to_string(l.ns / 1000) + " " + l.text);
    return out;
}

static void testModemAsBefore() {
    start();
    CHECK(board.cpuMhz == 80 && board.baud == modem::kBaud);
    std::vector<std::string> now = written(play(3, 90)), before;
    CHECK(clean());
    FILE* f = fopen("test/receiver_modem.txt", "r");
    CHECK(f);
    if (!f) return;
    static char line[2048];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (line[0] != '#') before.push_back(line);
    }
    fclose(f);
    CHECK(before.size() > 300 && now.size() == before.size());
    for (size_t i = 0; i < before.size() && i < now.size(); ++i) {
        CHECK(now[i] == before[i]);
        if (now[i] == before[i]) continue;
        printf("line %zu: %s\n    was: %s\n", i + 1, now[i].c_str(), before[i].c_str());
        break;
    }
    CHECK(board.commands.empty());   // only RadioLib speaks to the radio
}

static std::string pinsNow() {
    std::string s;
    for (int p : {9, 10, 2, 15, 16}) s += board.pinHigh(p) ? '1' : '0';
    return s;
}

// The kConfig that ends the follow mode, or a fresh start's: what follows,
// from the radio's start on. phaseUs: where in a millisecond that start is
// to be, as the modem counts those; -1 anywhere. *phaseUs is where it was.
static Played configured(const Bytes& config, uint32_t with, int64_t* phaseUs, int64_t waitUs, std::string* pins) {
    go(waitUs);
    board.calls.clear();
    board.noiseReads = 0;
    say(modem::kConfig, config);
    ear.change(modem::kBaud);
    for (int i = 0; i < 400 && board.calls.empty(); ++i) board.run(10);
    CHECK(!board.calls.empty());
    if (board.calls.empty()) return {};
    CHECK(board.calls[0].what.substr(0, 6) == "begin ");
    int64_t from = board.calls[0].atNs;
    *phaseUs = (from - board.bootNs) / 1000 % 1000;
    ear.listen();
    ear.frames.clear();
    board.runTo(from + 20000000);
    ear.listen();
    std::vector<rx::Board::Call> first = board.calls;
    std::vector<Frame> answers = ear.frames;
    CHECK(answers.size() >= 2 && answers[0].type == modem::kConfigured && answers[0].data == config);
    CHECK(answers[1].type == modem::kInfo && answers[1].text().find("c5-gate-modem 7 radio 0, ") == 0);
    Played p = play(with, 40);
    std::vector<Line> begins;
    for (const auto& c : first) begins.push_back({c.atNs - from - 20000000, c.what});
    p.calls.insert(p.calls.begin(), begins.begin(), begins.end());
    *pins = pinsNow();
    return p;
}

static bool alike(const std::vector<Line>& a, const std::vector<Line>& b) {
    if (a.size() != b.size()) return printf("%zu lines, not %zu\n", a.size(), b.size()), false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].text != b[i].text || std::abs(a[i].ns - b[i].ns) > 60000) {   // some turns of loop()
            printf("%lld %s\n  not %lld %s\n", (long long)a[i].ns, a[i].text.c_str(), (long long)b[i].ns, b[i].text.c_str());
            return false;
        }
    return true;
}

// After the follow mode the modem is as after a fresh start.
static void testModemAfterwards() {
    for (uint32_t round = 0; round < 6; ++round) {
        Bytes config = radioOf(2410000 + round * 3000, (int8_t)(round % 12 - 10));
        start();
        if (round % 3 == 1) {          // the modem has worked before
            say(modem::kConfig, radioOf(2470000));
            go(20000);
            play(round + 50, 12);
        } else if (round % 3 == 2) {   // or failed to
            board.radio = rx::Radio::BusyStuck;
            say(modem::kConfig, radioOf(2470000));
            go(4000000);
            board.radio = rx::Radio::Works;
        }
        sky.begin();
        follow(round & 1);
        fly(round % 4 * 400000);
        CHECK(silent());
        int64_t phase = 0, freshPhase = 0;
        std::string pins, freshPins;
        sky.on = false;
        Played after = configured(config, round, &phase, 2000 + rnd() % 3000, &pins);
        CHECK(clean() && board.cpuMhz == 80 && board.baud == modem::kBaud);

        Played fresh;
        int64_t waitUs = 5000;
        for (int tries = 0; tries < 5; ++tries) {
            board.now = (board.now / 1000000 + 1) * 1000000;
            start();
            fresh = configured(config, round, &freshPhase, waitUs, &freshPins);
            if (std::abs(freshPhase - phase) < 20) break;
            waitUs += (phase - freshPhase + 1000) % 1000;
        }
        CHECK(std::abs(freshPhase - phase) < 20);
        CHECK(alike(after.calls, fresh.calls));
        CHECK(alike(after.frames, fresh.frames));
        CHECK(pins == freshPins);
    }

    // With a kConfig that the modem refuses, the mode ends all the same.
    for (const Bytes& bad : {Bytes(), radioOf(2399000), radioOf(2450000, 13), Bytes(200, 7)}) {
        start();
        say(modem::kConfig, radioOf(2440000));
        go(20000);
        sky.begin();
        follow(true);
        fly(300000);
        say(modem::kConfig, bad);
        ear.change(modem::kBaud);
        go(400);   // the last stick packet's frame
        ear.frames.clear();
        go(20000);
        CHECK(ear.frames.size() == 1 && ear.frames[0].type == modem::kConfigured && ear.frames[0].data.empty());
        go(6000000);   // no radio started by itself
        CHECK(ear.frames.size() == 1);
        ear.frames.clear();
        say(modem::kHello);
        go(5000);
        CHECK(ear.frames.size() == 1 && ear.frames[0].text() == "c5-gate-modem 7 radio off");
        CHECK(board.calls.empty() && !board.txEnHigh && board.cpuMhz == 80 && !board.listens() && !board.pinHigh(9));
        say(modem::kConfig, radioOf(2440000));
        go(20000);
        CHECK(ear.last(modem::kConfigured)->data == radioOf(2440000) && clean());
    }
    // A radio that is dead by then: tried again as after a fresh start.
    std::vector<Line> tries[2];
    for (int fresh : {0, 1}) {
        start();
        if (!fresh) {
            board.radio = rx::Radio::ReadsZero;   // its next try would be in 5 s
            say(modem::kConfig, radioOf(2440000));
            go(500000);
            follow(false);
        }
        board.radio = rx::Radio::ReadsZero;
        board.calls.clear();
        say(modem::kConfig, radioOf(2440000));
        go(14000000);
        for (const auto& c : board.calls) tries[fresh].push_back({(c.atNs - board.calls[0].atNs) / 2000000 * 2000000, c.what});
    }
    CHECK(tries[0].size() >= 3 && alike(tries[0], tries[1]));
}

// ---- the follow mode ----

static void testOrders() {
    for (int before : {0, 1, 2}) {
        start();
        if (before) say(modem::kConfig, radioOf(2440000));
        go(20000);
        CHECK(board.pinHigh(9) == (before != 0));
        if (before == 2) board.radio = rx::Radio::ReadsZero;
        board.calls.clear();
        sky.begin();
        ear.frames.clear();
        int64_t saidNs = board.now;
        say(sim::kFollow, orderFor(sky.tx.uid, 7));
        go(20000);
        CHECK(ear.frames.size() == 1 && ear.frames[0].type == sim::kStatus && ear.frames[0].atNs < saidNs + 25000000);
        sim::Status s = ear.status();
        CHECK(s.id == 7 && s.radio == (before == 2 ? sim::Radio::Dead : sim::Radio::On) && s.state == elrs::State::Nothing);
        CHECK(silent() && board.cpuMhz == 160 && board.pinHigh(9));
        ear.frames.clear();
        say(modem::kHello);
        go(4000);
        CHECK(ear.frames.size() == 1 && ear.frames[0].type == modem::kInfo && ear.frames[0].text() == kFollows);
        board.radio = rx::Radio::Works;   // one that comes back is found
        go(3000000);
        CHECK(ear.status().radio == sim::Radio::On && ear.status().state == elrs::State::Following && silent());
        CHECK(board.pinHigh(kLed));

        // The same order again keeps following, with new counts.
        unsigned heard = board.heardOnAir, resets = board.commands[0x8A];
        say(sim::kFollow, orderFor(sky.tx.uid, 8));
        go(8000);
        CHECK(ear.status().id == 8 && ear.status().state == elrs::State::Following && ear.status().counts.received < 5);
        go(100000);
        CHECK(board.heardOnAir - heard > 45 && board.commands[0x8A] == resets);
        // Orders that it cannot take change nothing, and are not answered.
        ear.frames.clear();
        say(sim::kFollow, orderFor(sky.tx.uid, 9, elrs::kK1000.number));
        say(sim::kFollow, orderFor(sky.tx.uid, 0));
        say(sim::kFollow, Bytes(7, 1));
        say(sim::kFollow, Bytes(9, 1));
        go(150000);
        CHECK(ear.count(sim::kStatus) <= 1 && ear.frames.size() - ear.count(sim::kSticks) == ear.count(sim::kStatus));
        CHECK(ear.count(sim::kSticks) > 70);
        go(100000);
        CHECK(ear.status().id == 8);
        // Another pilot.
        sky.begin();
        const uint8_t other[6] = {9, 8, 7, 6, 5, 5};
        sky.tx.setUid(other);
        say(sim::kFollow, orderFor(other, 10));
        go(20000);
        CHECK(ear.status().id == 10 && ear.status().state == elrs::State::Nothing && board.commands[0x8A] == resets + 1);
        go(1400000);
        CHECK(ear.status().state == elrs::State::Following && silent());
    }
}

// Whatever comes, nothing goes out on the air.
static void testCannotTransmit() {
    for (bool wasModem : {false, true}) {
        start();
        if (wasModem) say(modem::kConfig, radioOf(2440000));
        go(20000);
        sky.begin();
        follow(true);
        board.commands.clear();
        fly(1400000);
        CHECK(ear.status().state == elrs::State::Following);
        for (unsigned type = 0; type < 256; ++type) {
            if (type == modem::kConfig || type == modem::kBootloader) continue;   // these end it: below
            for (size_t n : {(size_t)0, (size_t)(rnd() % 40), (size_t)(rnd() % 256)}) {
                say((uint8_t)type, random(n));
                go(1500 + rnd() % 3000);
            }
            CHECK(silent());
        }
        for (size_t n = 1; n <= 253; n += 4) {
            say(modem::kTx, random(n));
            say(modem::kHello);
            say(modem::kTx, random(3));
            go(1500 + rnd() % 2000);
        }
        CHECK(ear.count(modem::kTxDone) == 0 && ear.count(modem::kRx) == 0 && ear.count(modem::kNoise) == 0);
        CHECK(ear.status().state == elrs::State::Following);
        for (const char* text : {"c5-gate-modem", "\xEC\x04\x32\x62\x6C\x0B"})   // no frames at all
            board.say((const uint8_t*)text, strlen(text), ear.baud);
        fly(100000);
        CHECK(silent());
        // Long waits: over the modem's 5 s for its radio, and what a radio that
        // hears nothing gets, a minute long; a missed interrupt; a dead radio.
        sky.on = false;
        board.codeTimes = 40;
        go(70000000);
        CHECK(silent() && ear.baud == sim::kFastBaud && board.baud == modem::kBaud);
        ear.baud = modem::kBaud;
        for (rx::Radio dead : {rx::Radio::BusyStuck, rx::Radio::ReadsZero, rx::Radio::ReadsOnes}) {
            board.radio = dead;
            say(sim::kFollow, orderFor(random(6).data(), 20));
            go(100000);
            CHECK(ear.status().radio == sim::Radio::Dead);
            go(7000000);
            for (int i = 0; i < 20; ++i) say(modem::kTx, random(20)), go(20000);
            CHECK(silent());
        }
        board.radio = rx::Radio::Works;
        board.codeTimes = 1;
        sky.begin();
        say(sim::kFollow, orderFor(sky.tx.uid, 21));
        go(1500000);
        board.missEdge = true;
        go(300000);
        CHECK(ear.status().state == elrs::State::Following && silent());
        // Only what a receiver needs has gone over SPI (the board fails on others).
        for (const auto& c : board.commands) CHECK(c.first != 0x83 && c.first != 0x1A && c.first != 0x8E && c.first != 0x98 && c.first < 0xC0);
        CHECK(board.commands.size() == 13);
    }
}

struct Held {
    unsigned n = 0;
    double sum = 0, most = 0;
    double mean() const { return n ? sum / n : 0; }
};
// How long each stick packet took from its end to its frame's first byte, and
// that the frame says so.
static Held held() {
    Held h;
    size_t at = 0;
    for (const Frame& f : ear.frames) {
        sim::Sticks s;
        if (sky.sent.empty() || f.atNs < sky.sent[0].endNs) continue;   // of packets from before
        if (f.type != sim::kSticks || !sim::decodeSticks(f.data.data(), f.data.size(), &s)) continue;
        while (at < sky.sent.size() && sky.sent[at].endNs < f.atNs - 1500000) ++at;
        uint8_t sent[6];
        CHECK(at < sky.sent.size());
        if (at >= sky.sent.size()) break;
        memcpy(sent, sky.sent[at].bytes + 1, 6);
        sent[5] &= 0xBF;
        CHECK(!memcmp(sent, s.content, 6));
        double us = (double)(f.atNs - sky.sent[at].endNs) / 1000;
        CHECK(s.heldUs <= us + 1 && s.heldUs >= us - 16);   // steps of 4, and what it takes to write the frame
        ++h.n, h.sum += us, h.most = std::max(h.most, us);
    }
    return h;
}

static void testSticks() {
    for (bool fast : {false, true}) {
        start();
        go(3000);
        sky.begin();
        sky.tx.ppm = 35;
        int64_t from = board.now;
        follow(fast);
        fly(1500000);
        const Frame* first = nullptr;
        for (const Frame& f : ear.frames)
            if (f.type == sim::kSticks) {
                first = &f;
                break;
            }
        CHECK(first && first->atNs - from < 1330000000);   // two visits to the sync channel
        ear.frames.clear();
        sky.sent.clear();
        // With frames from the base station at any moment.
        for (int i = 0; i < 600; ++i) {
            unsigned what = rnd() % 6;
            if (what < 3 && fast) say(sim::kSpeed, speedOf(sim::kFastBaud));
            if (what == 3) say(modem::kHello);
            if (what == 4) say(sim::kFollow, orderFor(sky.tx.uid, 2));
            if (what == 5 && fast) say(modem::kHello), say(sim::kSpeed, speedOf(sim::kFastBaud));
            go(20 + rnd() % 30000);
        }
        CHECK(board.baud == ear.baud && ear.badFrames() == 0);
        go(3000);
        ear.listen();
        size_t sent = sky.sent.size();
        Held h = held();
        CHECK(h.n + 4 >= sent && h.n > 3000);   // the last ones are on their way
        printf("test_receiver: at %u baud a stick packet is held %.0f us, %.0f at most, by the virtual clock\n", ear.baud, h.mean(), h.most);
        CHECK(h.most < 60);   // never behind an answer
        CHECK(ear.status().counts.expected - ear.status().counts.received <= 1 && silent());
    }
}

static void testSpeed() {
    // Not in the modem's mode.
    start();
    ear.frames.clear();
    say(sim::kSpeed, speedOf(sim::kFastBaud));
    go(10000);
    CHECK(ear.count(sim::kSpeedIs) == 0 && board.baud == modem::kBaud);

    sky.begin();
    follow(false);
    fly(1400000);
    // Another speed, or a frame of another size: ignored.
    ear.frames.clear();
    for (uint32_t baud : {115200u, 0u, 1000000u, 2000001u}) {
        Bytes b(4);
        for (int i = 0; i < 4; ++i) b[(size_t)i] = (uint8_t)(baud >> 8 * i);
        say(sim::kSpeed, b);
    }
    say(sim::kSpeed, Bytes(3, 0));
    go(20000);
    CHECK(ear.count(sim::kSpeedIs) == 0 && board.baud == modem::kBaud);
    say(sim::kSpeed, speedOf(modem::kBaud));   // the one it has
    go(10000);
    CHECK(ear.count(sim::kSpeedIs) == 1 && ear.last(sim::kSpeedIs)->data == speedOf(modem::kBaud));

    for (int round = 0; round < 20; ++round) {
        go(rnd() % 4000);
        ear.frames.clear();
        int64_t askedNs = board.now;
        changeSpeed(sim::kFastBaud);
        go(12000);
        // The answer and a status, at the new speed.
        const Frame* is = ear.last(sim::kSpeedIs);
        CHECK(is->data == speedOf(sim::kFastBaud) && is->atNs < askedNs + 8000000 && ear.count(sim::kStatus) == 1);
        CHECK(ear.last(sim::kStatus)->atNs > is->atNs && ear.last(sim::kStatus)->atNs < is->atNs + 100000);
        // Kept while good frames of any kind come, 290 ms apart.
        for (int i = 0; i < 3; ++i) {
            go(270000);
            say(i & 1 ? 0x44 : (uint8_t)modem::kTx, random(5));
            go(3000);
            CHECK(board.baud == sim::kFastBaud);
        }
        if (round & 1) {   // back when asked
            changeSpeed(modem::kBaud);
            go(5000);
            CHECK(board.baud == modem::kBaud && ear.last(sim::kSpeedIs)->data == speedOf(modem::kBaud));
        } else {           // and by itself, whatever is no good frame
            int64_t lastNs = board.now;
            while (board.now < lastNs + 296000000) {
                Bytes b = random(6);
                board.say(b.data(), 6, rnd() % 2 ? modem::kBaud : sim::kFastBaud);
                CHECK(board.baud == sim::kFastBaud);
                go(9000);
            }
            go(20000);
            CHECK(board.baud == modem::kBaud && board.speedAtNs > lastNs + 290000000 && board.speedAtNs < lastNs + 305000000);
            ear.baud = modem::kBaud;
            ear.parser = modem::Parser();
            go(30000);
            ear.frames.clear();
            say(modem::kHello);
            go(8000);
            CHECK(ear.count(modem::kInfo) == 1);
        }
        CHECK(silent());
    }
}

static void testUid() {
    for (int round = 0; round < 32; ++round) {
        start();
        go(2000);
        Bytes uid = random(6), other = random(6);
        for (int i = 0; i < round * 5; ++i) say(modem::kHello), go(400);   // the core's buffer goes round
        go(20000);
        if (round & 4) say(sim::kFollow, orderFor(other.data(), 1)), go(20000);
        sky.begin();
        sky.tx.setUid(uid.data());
        // Into the core's buffer too: it comes while the radio starts.
        if (round & 8) say(sim::kFollow, orderFor(uid.data(), 8));
        follow(round & 1);
        if (round & 2) {   // one that broke on the way
            uint8_t frame[32];
            size_t n = modem::encode(sim::kFollow, orderFor(uid.data(), 9).data(), sim::kFollowBytes, frame, sizeof frame);
            frame[n - 1] ^= 1;
            board.say(frame, n, ear.baud);
        }
        fly(rnd() % 1000000);
        uint32_t word = elrs::keysOf(uid.data()).syncWord;
        CHECK(board.inMemory(uid.data(), 6) >= 2 && board.inMemory(sky.tx.hops, 40) == 1);
        ear.frames.clear();
        say(modem::kConfig, round % 3 ? radioOf(2440000) : Bytes());
        if (!(round & 1)) say(modem::kHello);   // right behind it: still answered
        ear.change(modem::kBaud);
        go(30000);
        CHECK(ear.count(modem::kConfigured) == 1);
        if (!(round & 1)) CHECK(ear.count(modem::kInfo) == (round % 3 ? 2u : 1u));
        for (const uint8_t* u : {uid.data(), other.data()})
            for (size_t n = 4, i = 0; i + n <= 6; ++i) CHECK(board.inMemory(u + i, n) == 0);
        CHECK(board.inMemory((const uint8_t*)&word, 4) == 0 && board.inMemory(sky.tx.hops, 40) == 0 && clean());
    }
}

// ---- the bootloader ----

static void testLoader() {
    enum Mode { First, Idle, Modem, ModemDead, Follow, FollowDead, FollowFast, FellBack, Ended, Refused, Modes };
    for (int mode = 0; mode < Modes; ++mode)
        for (int way : {0, 1})
            for (int radio = 1; radio < (mode == ModemDead || mode == FollowDead ? 4 : 2); ++radio) {
                start();
                board.wrong.clear();
                if (mode > First) go(1100000);
                if (mode == Modem) say(modem::kConfig, radioOf(2440000)), go(50000);
                if (mode == ModemDead) board.radio = (rx::Radio)radio, say(modem::kConfig, radioOf(2440000)), go(100000 + rnd() % 9000000);
                if (mode >= Follow) {
                    sky.begin();
                    if (mode == FollowDead) board.radio = (rx::Radio)radio;
                    follow(mode >= FollowFast);
                    fly(1000000 + rnd() % 700000);
                }
                if (mode == FellBack) go(330000), ear.baud = modem::kBaud;
                if (mode >= Ended) {
                    say(modem::kConfig, mode == Ended ? radioOf(2440000) : Bytes(3, 9));
                    ear.change(modem::kBaud);
                    go(30000);
                }
                CHECK(!board.inLoader && board.baud == ear.baud);
                if (mode == FollowDead) go(rnd() % 1000000);   // also while the radio is tried
                int64_t from = way ? (say(modem::kBootloader), board.toBoard.freeNs()) : board.say(kLoaderCommand, 6, ear.baud);
                go(mode == ModemDead ? 3200000 : 60000);
                CHECK(board.inLoader && from <= board.now);
                CHECK(board.cpuMhz == 80 && board.baud == modem::kBaud && board.pinHigh(kReset) && !board.pinHigh(kTxEn));
                CHECK(clean());
            }
    // In the first second: from the moment that the UART is there.
    start();
    board.say(kLoaderCommand, 6, modem::kBaud);
    go(500);
    CHECK(board.inLoader);
    // Among other bytes, and while stick packets come.
    start();
    sky.begin();
    follow(true);
    fly(1400000);
    for (int i = 0; i < 40; ++i) {
        Bytes b = random(200);
        board.say(b.data(), b.size(), ear.baud);
        go(1000);
    }
    CHECK(!board.inLoader);
    go(1500);
    board.say(kLoaderCommand, 6, ear.baud);
    go(3000);
    CHECK(board.inLoader && clean());
}

// ---- with the base station's end ----

struct Base : sim::Talk::Line {
    sim::Talk talk{*this};
    uint32_t outBaud = modem::kBaud;
    unsigned losePercent = 0;                            // of the frames, each way
    unsigned breakPercent = 0;                           // of those from the board, a byte wrong
    unsigned sticks = 0, seen = 0;
    int64_t sticksAtNs = 0;
    uint32_t bad = 0;

    Base() {
        ear = Ear();
        board.fromBoard.deafUntil(board.now);
    }
    void write(const uint8_t* frame, size_t n) override {
        if (rnd() % 100 >= losePercent) board.say(frame, n, outBaud);
    }
    void speed(uint32_t b) override {
        outBaud = b;
        ear.change(b);
    }
    uint32_t ms() const { return (uint32_t)(board.now / 1000000); }
    void run(int64_t us) {
        for (int64_t end = board.now + us * 1000; board.now < end;) {
            go(500);
            for (; seen < ear.frames.size(); ++seen) {
                const Frame& f = ear.frames[seen];
                if (rnd() % 100 < breakPercent) {
                    ++bad;
                    continue;
                }
                if (rnd() % 100 < losePercent) continue;
                talk.heard(f.type, f.data.data(), f.data.size(), ms());
                if (f.type == sim::kSticks) ++sticks, sticksAtNs = f.atNs;
            }
            talk.broken(bad + ear.badFrames(), ms());
            talk.tick(ms());
        }
    }
    // Followed, with both ends at one speed.
    bool settled(bool fast = true) const {
        return talk.taken() && talk.baud() == board.baud && (!fast || board.baud == sim::kFastBaud);
    }
    // How long until then, in ms.
    int settles(int most, bool fast = true) {
        for (int i = 0; i < most; ++i) {
            if (settled(fast)) return i;
            run(1000);
        }
        return most;
    }
};

static sim::Follow orderOf(const Tx& tx, uint8_t id) {
    sim::Follow f;
    f.id = id, f.rate = elrs::kLora500.number;
    memcpy(f.uid, tx.uid, sizeof f.uid);
    return f;
}

static void testTalk() {
    int slowest = 0;
    for (int round = 0; round < 6; ++round) {
        start();
        go(rnd() % 40000);
        if (round & 1) say(modem::kConfig, radioOf(2440000)), go(50000);
        board.calls.clear();
        sky.begin();
        Base base;
        base.talk.begin(orderOf(sky.tx, 5), base.ms());
        CHECK(base.settles(200) < 60);
        base.run(1400000);
        CHECK(base.sticks > 50 && base.talk.taken());
        // It flies on and on at the faster speed.
        unsigned sticks = base.sticks;
        for (int i = 0; i < 20; ++i) {
            base.run(100000);
            CHECK(base.settled());
        }
        CHECK(base.sticks - sticks >= 980 && ear.badFrames() == 0 && silent());

        // The board restarts: found again, with the order.
        board.start(rnd());
        int ms = base.settles(3000);
        slowest = std::max(slowest, ms);
        CHECK(ms < 900);
        base.run(1400000);
        sticks = base.sticks;
        base.run(500000);
        CHECK(base.sticks - sticks > 240 && clean());

        // Frames lost both ways: the sticks that come are those not lost.
        base.losePercent = 5 + (unsigned)round * 6;
        for (int i = 0; i < 6; ++i) {
            sticks = base.sticks;
            base.run(1000000);
            CHECK(base.sticks - sticks > 60);
        }
        base.losePercent = 0;
        CHECK(base.settles(3000, false) < 1200);   // when many were lost, at modem::kBaud
        CHECK(clean());

        // The base station restarts, for longer than the board keeps the
        // faster speed, and begins at modem::kBaud.
        go(350000);
        Base again;
        again.talk.begin(orderOf(sky.tx, 6), again.ms());
        ms = again.settles(3000);
        CHECK(ms < 900 && ear.status().id == 6);
        again.run(300000);
        CHECK(again.sticks > 100 && silent());

        // Another pilot, and off: the modem, at once.
        sky.begin();
        const uint8_t other[6] = {3, 1, 4, 1, 5, (uint8_t)round};
        sky.tx.setUid(other);
        again.talk.order(orderOf(sky.tx, 9), again.ms());
        again.run(60000);
        CHECK(again.settled() && ear.status().id == 9);
        modem::Radio r;
        r.khz = 2455000;
        ear.frames.clear();
        again.seen = 0;
        again.talk.end(r);
        go(25000);
        CHECK(ear.count(modem::kConfigured) == 1 && ear.last(modem::kInfo)->text().find("c5-gate-modem 7 radio 0, 2455000") == 0);
        CHECK(!board.calls.empty() && board.cpuMhz == 80 && clean());
    }
    printf("test_receiver: a board that restarts is followed with again after %d ms at most\n", slowest);

    // A line that breaks the faster frames: slower, for good, and flown.
    start();
    sky.begin();
    Base base;
    base.talk.begin(orderOf(sky.tx, 5), base.ms());
    base.run(1500000);
    CHECK(base.settled());
    base.breakPercent = 10;
    base.run(500000);
    CHECK(base.talk.baud() == modem::kBaud && board.baud == modem::kBaud);
    base.breakPercent = 0;
    unsigned sticks = base.sticks;
    base.run(2000000);
    CHECK(base.talk.baud() == modem::kBaud && base.sticks - sticks > 980 && silent());
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);   // what is said before a sanitizer stops it
    if (argc == 4 && !strcmp(argv[1], "play")) {
        board.start();
        for (const std::string& l : written(play((uint32_t)atoi(argv[2]), (unsigned)atoi(argv[3])))) printf("%s\n", l.c_str());
        return !board.wrong.empty();
    }
    testModemAsBefore();
    testModemAfterwards();
    testOrders();
    testCannotTransmit();
    testSticks();
    testSpeed();
    testUid();
    testLoader();
    testTalk();
    printf("test_receiver: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
