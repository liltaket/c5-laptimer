// The SX1281 driver (src/sx1281.cpp) against a simulated chip: the transmit
// limits and amplifier sequencing, receiving without waiting, and the LoRa
// packet header (src/lora_packet.cpp).
#include <stdio.h>
#include <string.h>

#include <vector>

#include "lora_packet.h"
#include "sx1281.h"

static int checks = 0, fails = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++fails; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

struct FakeChip : sx::Hal {
    uint8_t regs[0x1000] = {};
    std::vector<std::vector<uint8_t>> log;
    bool tx = false, rx = false, inReset = false, bothSeen = false, txenSeen = false;
    bool txWithoutPower = false;   // TXEN rose before an accepted power setting
    bool powerAccepted = false;
    int resets = 0;
    uint32_t now = 0;
    uint16_t irq = 0;
    int txStarts = 0;
    // faults
    bool dead = false, noTxDone = false, rejectPower = false, dieAfterPower = false, busyStuck = false;
    uint8_t lastOp = 0;
    // a received packet waiting in the buffer
    std::vector<uint8_t> rxPacket;
    uint8_t rxRssiByte = 180;   // -90 dBm
    int8_t rxSnrByte = 40;      // +10 dB

    bool transfer(const uint8_t* t, uint8_t* r, size_t n) override {
        log.emplace_back(t, t + n);
        if (r) memset(r, dead ? 0xFF : 0x44, n);
        if (dead) return true;
        uint8_t op = t[0];
        if (op == 0xC0 && r) {
            bool refused = rejectPower && lastOp == 0x8E;
            r[0] = refused ? 0x54 : 0x44;
            if (lastOp == 0x8E) powerAccepted = !refused;
        }
        if (op == 0x18) regs[((t[1] << 8) | t[2]) & 0xFFF] = t[3];
        if (op == 0x19 && r) r[4] = regs[((t[1] << 8) | t[2]) & 0xFFF];
        if (op == 0x15 && r) r[2] = (uint8_t)(irq >> 8), r[3] = (uint8_t)irq;
        if (op == 0x97) irq = 0;
        if (op == 0x17 && r) r[2] = (uint8_t)rxPacket.size(), r[3] = 0;
        if (op == 0x1D && r) r[2] = rxRssiByte, r[3] = (uint8_t)rxSnrByte;
        if (op == 0x1B && r)
            for (size_t i = 3; i < n && i - 3 < rxPacket.size(); ++i) r[i] = rxPacket[i - 3];
        if (op == 0x1F && r) r[2] = 210;   // -105 dBm
        if (op == 0x83) {
            ++txStarts;
            CHECK(tx && !rx);
            if (!noTxDone) irq = 0x0001;
        }
        if (op == 0x8E) powerAccepted = false;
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
        if (l && !powerAccepted) txWithoutPower = true;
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
    for (int asked : {-18, -10, -4}) {
        FakeChip chip;
        sx::Radio radio(chip);
        CHECK(radio.begin());
        radio.arm();
        sx::TxResult r;
        CHECK(radio.transmit(kHello, 5, asked, r));
        CHECK(r.txDone && r.dio1Seen);
        CHECK(r.dbm == asked);
        CHECK(chip.maxPowerByte() == asked + 18);
        CHECK(!chip.tx && !chip.rx && !chip.bothSeen && !chip.txWithoutPower);
        CHECK(chip.txStarts == 1);
        CHECK(chip.count(0xD1) == 0 && chip.count(0xD2) == 0 && chip.count(0x98) == 0);
    }
    // Outside -18..-4 dBm: refused, not clamped. Nothing reaches the chip.
    for (int asked : {-127, -40, -19, -3, 0, 5, 13, 127}) {
        FakeChip chip;
        sx::Radio radio(chip);
        CHECK(radio.begin());
        size_t before = chip.log.size();
        radio.arm();
        sx::TxResult r;
        CHECK(!radio.transmit(kHello, 5, asked, r));
        CHECK(chip.log.size() == before && !chip.txenSeen && chip.txStarts == 0);
        CHECK(!strcmp(radio.error(), "transmit power outside the limits"));
    }
    CHECK(sx::txPowerAllowed(-18) && sx::txPowerAllowed(-4));
    CHECK(!sx::txPowerAllowed(-19) && !sx::txPowerAllowed(-3));
}

static void nothingTransmitsUnasked() {
    FakeChip chip;
    sx::Radio radio(chip);
    CHECK(radio.begin());
    CHECK(radio.startReceive(true));
    CHECK(chip.rx && !chip.tx);
    float dbm;
    CHECK(radio.rssi(&dbm) && dbm == -105.0f);
    sx::Packet p;
    CHECK(!radio.receive(p, 20));
    radio.standby();
    CHECK(!chip.rx && !chip.tx);
    sx::TxResult r;
    CHECK(!radio.transmit(kHello, 5, -18, r));   // not armed
    CHECK(chip.txStarts == 0 && chip.count(0x8E) == 0 && !chip.txenSeen);

    radio.arm();
    CHECK(radio.transmit(kHello, 5, -18, r));
    CHECK(!radio.transmit(kHello, 5, -18, r));   // arm() covers one packet
    CHECK(chip.txStarts == 1);
    // A raw transmit command outside transmit() never reaches the chip.
    CHECK(chip.count(0x83) == 1);
}

static void faultsLeaveTheFrontEndOff() {
    {   // no chip (SPI reads 0xFF)
        FakeChip chip;
        chip.dead = true;
        sx::Radio radio(chip);
        CHECK(!radio.begin());
        CHECK(!strcmp(radio.error(), "no answer on SPI"));
        CHECK(!radio.startReceive(true) && !chip.rx);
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
        CHECK(!radio.ready());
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

static void receiveWithoutWaiting() {
    FakeChip chip;
    sx::Radio radio(chip);
    sx::Packet p;
    CHECK(radio.pollReceive(p) == -1);   // not started
    CHECK(radio.begin() && radio.startReceive(true));
    CHECK(radio.pollReceive(p) == 0);

    uint8_t buf[sx::kMaxPayload];
    const uint8_t body[] = {'h', 'i'};
    size_t n = lorapkt::encode(lorapkt::kTypeTest, 0x1234, body, 2, buf, sizeof buf);
    chip.rxPacket.assign(buf, buf + n);
    chip.irq = 0x0002;   // RxDone
    CHECK(radio.pollReceive(p) == 1);
    CHECK(p.len == n && !memcmp(p.data, buf, n));
    CHECK(p.rssiDbm == -90.0f && p.snrDb == 10.0f);
    CHECK(chip.irq == 0);
    lorapkt::Packet d;
    CHECK(lorapkt::decode(p.data, p.len, d));
    CHECK(d.type == lorapkt::kTypeTest && d.seq == 0x1234 && d.len == 2 && d.body[0] == 'h');

    chip.irq = 0x0040 | 0x0002;   // CRC error: dropped and counted
    CHECK(radio.pollReceive(p) == 0 && radio.badPackets() == 1 && chip.irq == 0);
    chip.irq = 0x0020;            // header error
    CHECK(radio.pollReceive(p) == 0 && radio.badPackets() == 2);

    chip.dead = true;   // a chip that stops answering is an error, not bad packets
    CHECK(radio.pollReceive(p) == -1 && radio.badPackets() == 2);
    CHECK(!strcmp(radio.error(), "no answer on SPI"));
    float dbm;
    CHECK(!radio.rssi(&dbm));
    CHECK(!chip.txenSeen);
}

static void packetHeader() {
    uint8_t buf[sx::kMaxPayload];
    uint8_t big[lorapkt::kMaxBody + 1] = {};
    CHECK(lorapkt::encode(1, 0, big, lorapkt::kMaxBody + 1, buf, sizeof buf) == 0);
    CHECK(lorapkt::encode(1, 0, big, lorapkt::kMaxBody, buf, sizeof buf) == sx::kMaxPayload);
    CHECK(lorapkt::encode(1, 0, big, 4, buf, 9) == 0);   // no room
    size_t n = lorapkt::encode(7, 0xBEEF, nullptr, 0, buf, sizeof buf);
    CHECK(n == lorapkt::kHeader);
    CHECK(buf[0] == 0xC5 && buf[1] == 1 && buf[2] == 7 && buf[3] == 0xEF && buf[4] == 0xBE && buf[5] == 0);
    lorapkt::Packet d;
    CHECK(lorapkt::decode(buf, n, d) && d.type == 7 && d.seq == 0xBEEF && d.len == 0);
    CHECK(!lorapkt::decode(buf, n - 1, d));   // short
    buf[0] = 0xC4;
    CHECK(!lorapkt::decode(buf, n, d));       // another format
    buf[0] = 0xC5, buf[1] = 2;
    CHECK(!lorapkt::decode(buf, n, d));       // another version
    buf[1] = 1, buf[5] = 3;
    CHECK(!lorapkt::decode(buf, n, d));       // length does not match
    const char* text = "C5TIMER TEST 1";      // the board test firmware's packets are not ours
    CHECK(!lorapkt::decode((const uint8_t*)text, strlen(text), d));
}

// The time on air (datasheet 7.4.4.1), worked out by hand for these.
static void airtime() {
    // SF7, 812.5 kHz, 34 bytes: 12 + 4.25 + 8 + ceil(288 / 28) * 5 = 79.25 symbols of 157.54 us.
    CHECK(air::airtimeUs({7, 812500}, 34) == 12485);
    // SF9, 406.25 kHz, 14 bytes: 12 + 4.25 + 8 + ceil(120 / 36) * 5 = 44.25 symbols of 1260.3 us.
    CHECK(air::airtimeUs({9, 406250}, 14) == 55769);
    // SF5: 6.25 symbols of sync, no 8 extra bits: 12 + 6.25 + 8 + ceil(124 / 20) * 5 = 61.25 x 19.69 us.
    CHECK(air::airtimeUs({5, 1625000}, 14) == 1206);
    // SF12: symbols of 4 * (SF - 2) bits: 12 + 4.25 + 8 + ceil(236 / 40) * 5 = 54.25 x 20165 us.
    CHECK(air::airtimeUs({12, 203125}, 30) == 1093947);
    CHECK(air::airtimeUs({7, 500000}, 10) == 0 && !air::valid({4, 812500}) && !air::valid({13, 812500}));
    CHECK(air::snrLimitDb(7) == -7.5f && air::snrLimitDb(12) == -20.0f);
}

// Another modulation reaches the chip with its own codes and SF register.
static void modulation() {
    FakeChip chip;
    sx::Radio radio(chip);
    CHECK(!radio.setModulation({7, 500000}) && radio.modulation() == air::kModulation);
    CHECK(radio.setModulation({10, 406250}));
    CHECK(radio.begin());
    bool seen = false;
    for (auto& c : chip.log)
        if (c.size() == 4 && c[0] == 0x8B) seen = c[1] == 0xA0 && c[2] == 0x26 && c[3] == 0x01;
    CHECK(seen);
    CHECK(chip.regs[0x925] == 0x32);
}

// A fifth of the time on the air, with a bucket for bursts.
static void budget() {
    static_assert(air::kShare == 5, "the numbers below");
    air::Budget b;
    CHECK(b.afford(0, air::kBudgetUs) && !b.afford(0, air::kBudgetUs + 1));
    b.spend(1000, 600000);
    CHECK(b.leftUs(1000) == 400000 && b.leftUs(2000) == 600000);   // 1 s refills 200 ms
    b.spend(2000, 1200000);                                         // a reply that had to go
    CHECK(b.leftUs(2000) == -600000 && !b.afford(4000, 1));
    CHECK(b.leftUs(2000 + 8000) == air::kBudgetUs);                 // full again, no more
    b.spend(20000, 3000000);
    CHECK(b.leftUs(20000) == -air::kBudgetUs);                      // debt is capped
    b.spend(0xFFFFFF00u, 0);                                        // the millisecond clock wraps
    CHECK(b.leftUs(0x100) == air::kBudgetUs);
}

int main() {
    budget();
    airtime();
    modulation();
    transmitLimits();
    nothingTransmitsUnasked();
    faultsLeaveTheFrontEndOff();
    receiveWithoutWaiting();
    packetHeader();
    printf("test_lora: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
