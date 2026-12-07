// PC tests: the radio's transmit limits against a fake SX1281, and the small
// pure functions. test/run.sh
#include <stdio.h>
#include <string.h>

#include <vector>

#include "../src/logic.h"
#include "../src/sx1281.h"

static int failures = 0;
#define CHECK(x)                                                   \
    do {                                                           \
        if (!(x)) {                                                \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x);    \
            ++failures;                                            \
        }                                                          \
    } while (0)

struct FakeChip : sx::Hal {
    uint8_t regs[0x1000] = {};
    std::vector<std::vector<uint8_t>> log;
    bool tx = false, rx = false, inReset = false, bothSeen = false, txenSeen = false;
    int resets = 0;
    uint32_t now = 0;
    uint16_t irq = 0;
    int txStarts = 0;
    // faults
    bool dead = false, noTxDone = false, rejectPower = false, dieAfterPower = false, busyStuck = false;
    uint8_t lastOp = 0;

    bool transfer(const uint8_t* t, uint8_t* r, size_t n) override {
        log.emplace_back(t, t + n);
        if (r) memset(r, dead ? 0xFF : 0x44, n);
        if (dead) return true;
        uint8_t op = t[0];
        if (op == 0xC0 && r) r[0] = (rejectPower && lastOp == 0x8E) ? 0x54 : 0x44;
        if (op == 0x18) regs[((t[1] << 8) | t[2]) & 0xFFF] = t[3];
        if (op == 0x19 && r) r[4] = regs[((t[1] << 8) | t[2]) & 0xFFF];
        if (op == 0x15 && r) r[2] = irq >> 8, r[3] = irq & 0xFF;
        if (op == 0x97) irq = 0;
        if (op == 0x83) {
            ++txStarts;
            CHECK(tx && !rx);
            if (!noTxDone) irq = 0x0001;
        }
        if (op != 0xC0) lastOp = op;
        if (op == 0x8E && dieAfterPower) dead = true;
        return true;
    }
    bool busy() override { return busyStuck; }
    bool dio1() override { return irq != 0; }
    void nreset(bool l) override {
        resets += !l && !inReset;
        inReset = !l;
    }
    void txen(bool l) override {
        tx = l;
        txenSeen |= l;
        bothSeen |= tx && rx;
    }
    void rxen(bool l) override {
        rx = l;
        bothSeen |= tx && rx;
    }
    void delayMs(uint32_t ms) override { now += ms; }
    uint32_t millis() override { return now++; }

    int count(uint8_t op) const {
        int c = 0;
        for (auto& m : log) c += m[0] == op;
        return c;
    }
    int maxPowerByte() const {
        int m = -1;
        for (auto& c : log)
            if (c[0] == 0x8E && c[1] > m) m = c[1];
        return m;
    }
};

static const uint8_t kHello[] = "hello";

static void transmitLimits() {
    for (int asked : {-127, -40, -18, -14, -10, -9, 0, 5, 13, 127}) {
        FakeChip chip;
        sx::Radio radio(chip);
        CHECK(radio.begin());
        radio.arm();
        sx::TxResult r;
        CHECK(radio.transmit(kHello, 5, asked, r));
        CHECK(r.txDone && r.dio1Seen);
        CHECK(r.dbm >= sx::kMinTxDbm && r.dbm <= sx::kMaxTxDbm);
        CHECK(chip.maxPowerByte() == r.dbm + 18);
        CHECK(chip.maxPowerByte() <= 8);   // -10 dBm
        CHECK(!chip.tx && !chip.rx && !chip.bothSeen);
        CHECK(chip.txStarts == 1);
        CHECK(chip.count(0xD1) == 0 && chip.count(0xD2) == 0 && chip.count(0x98) == 0);
    }
}

static void nothingTransmitsUnasked() {
    FakeChip chip;
    sx::Radio radio(chip);
    CHECK(radio.begin());
    CHECK(radio.startReceive(true));
    CHECK(chip.rx && !chip.tx);
    float dbm;
    CHECK(radio.rssi(&dbm));
    sx::Packet p;
    CHECK(!radio.receive(p, 20));
    radio.standby();
    sx::TxResult r;
    CHECK(!radio.transmit(kHello, 5, -18, r));   // not armed
    CHECK(chip.txStarts == 0 && chip.count(0x8E) == 0 && !chip.txenSeen);

    radio.arm();
    CHECK(radio.transmit(kHello, 5, -18, r));
    CHECK(!radio.transmit(kHello, 5, -18, r));   // arm() covers one packet
    CHECK(chip.txStarts == 1);
}

static void faultsLeaveTheFrontEndOff() {
    {
        FakeChip chip;
        chip.dead = true;
        sx::Radio radio(chip);
        CHECK(!radio.begin());
        radio.arm();
        sx::TxResult r;
        CHECK(!radio.transmit(kHello, 5, -18, r));
        CHECK(!chip.txenSeen && chip.txStarts == 0);
    }
    {
        FakeChip chip;
        chip.busyStuck = true;
        sx::Radio radio(chip);
        CHECK(!radio.begin());
        CHECK(chip.log.empty() && !chip.txenSeen);
    }
    {   // the chip refuses the power setting: no SetTx, no TXEN
        FakeChip chip;
        sx::Radio radio(chip);
        CHECK(radio.begin());
        chip.rejectPower = true;
        radio.arm();
        sx::TxResult r;
        CHECK(!radio.transmit(kHello, 5, -18, r));
        CHECK(!chip.txenSeen && chip.txStarts == 0 && chip.resets == 2 && !chip.inReset);
    }
    {   // SPI dies right after the power setting
        FakeChip chip;
        sx::Radio radio(chip);
        CHECK(radio.begin());
        chip.dieAfterPower = true;
        radio.arm();
        sx::TxResult r;
        CHECK(!radio.transmit(kHello, 5, -18, r));
        CHECK(!chip.txenSeen && chip.txStarts == 0 && chip.resets == 2 && !chip.inReset);
    }
    {   // TxDone never comes
        FakeChip chip;
        sx::Radio radio(chip);
        CHECK(radio.begin());
        chip.noTxDone = true;
        radio.arm();
        sx::TxResult r;
        CHECK(!radio.transmit(kHello, 5, -18, r));
        CHECK(!chip.tx && !chip.rx && chip.resets == 2 && !chip.inReset);
    }
}

static void pureLogic() {
    CHECK(logic::rssiFromDb(-10) == 0);
    CHECK(logic::rssiFromDb(-3) == 112);
    CHECK(logic::rssiFromDb(100) == 1023);

    logic::PassDetector d;
    d.start(500, 1000);
    uint64_t t = 0;
    auto feed = [&](int v, int ms) {
        bool hit = false;
        for (int i = 0; i < ms; ++i, t += 1000) hit |= d.sample(v, t);
        return hit;
    };
    CHECK(!feed(900, 50));      // already above at start: not a pass
    CHECK(!feed(100, 100));
    CHECK(!feed(600, 100));
    CHECK(!feed(800, 100));
    CHECK(feed(100, 10));
    CHECK(d.passes() == 1 && d.peak() == 800 && d.lapUs() == 0);
    CHECK(!feed(100, 1790));
    CHECK(!feed(600, 100));
    CHECK(!feed(800, 100));
    CHECK(feed(100, 10));
    CHECK(d.passes() == 2 && d.lapUs() == 2000000);
    CHECK(!feed(800, 20));      // inside the minimum lap time
    CHECK(!feed(100, 20));
    CHECK(d.passes() == 2);

    CHECK(logic::nmeaValid("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47"));
    CHECK(!logic::nmeaValid("$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*48"));
    CHECK(!logic::nmeaValid("garbage"));
    int fix, sats;
    CHECK(logic::parseGga("$GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47", &fix, &sats));
    CHECK(fix == 1 && sats == 8);
    CHECK(logic::parseGga("$GNGGA,,,,,,0,00,99.99,,,,,,*56", &fix, &sats) && fix == 0 && sats == 0);

    CHECK(logic::bqBatteryMv(0) == 2304 && logic::bqBatteryMv(0xE4) == 4304);
    CHECK(logic::bqBusMv(0x80 | 24) == 5000);

    logic::LowBatteryGuard g;
    for (int i = 0; i < 9; ++i) CHECK(!g.sample(true, 3200));
    CHECK(g.sample(true, 3200));
    logic::LowBatteryGuard h;
    for (int i = 0; i < 50; ++i) CHECK(!h.sample(false, 3200) && !h.sample(true, 2304));
}

int main() {
    transmitLimits();
    nothingTransmitsUnasked();
    faultsLeaveTheFrontEndOff();
    pureLogic();
    printf(failures ? "%d FAILED\n" : "all host tests passed\n", failures);
    return failures ? 1 : 0;
}
