#include "receiver_board.h"

#include <stdarg.h>
#include <string.h>

#include <algorithm>

#include "Arduino.h"
#include "RadioLib.h"
#include "SPI.h"
#include "user_interface.h"

extern char programDataBegin[], programDataEnd[], programBssBegin[], programBssEnd[];

// The core's own, before each loop(): the CPU at the speed of the build.
extern "C" __attribute__((weak)) void preloop_update_frequency() { system_update_cpu_freq(SYS_CPU_80MHZ); }

HardwareSerial Serial;
EspClass ESP;
SPIClass SPI;

namespace rx {

Board board;

namespace {

constexpr int kNss = 15, kDio1 = 4, kReset = 2, kBusy = 5, kRxEn = 9, kTxEn = 10;
constexpr size_t kFifo = 128, kRxInterrupt = 16;   // the core's threshold
struct Loader {};                                  // thrown where the program ends in the ROM

// The program's variables, with the sanitizer's zones between them.
struct Memory {
    volatile char *from, *to;
};
Memory memoryOf(int which) {
    return which ? Memory{programBssBegin, programBssEnd} : Memory{programDataBegin, programDataEnd};
}
__attribute__((no_sanitize("address"))) std::vector<char> copyOf(const Memory& m) {
    std::vector<char> v;
    v.reserve((size_t)((uintptr_t)m.to - (uintptr_t)m.from));
    for (volatile char* p = m.from; (uintptr_t)p < (uintptr_t)m.to; ++p) v.push_back((char)*p);
    return v;
}
__attribute__((no_sanitize("address"))) void restore(const Memory& m, const std::vector<char>& v) {
    volatile char* p = m.from;
    for (char c : v) *p++ = c;
}

unsigned countOf(const char* data, size_t size, const uint8_t* bytes, size_t n) {
    unsigned count = 0;
    for (const char* end = data + size; (data = std::search(data, end, (const char*)bytes, (const char*)bytes + n)) != end; ++data) ++count;
    return count;
}

}  // namespace

// ---- the clock ----

// Called millions of times: what mostly has nothing to do is a function of
// its own, as the sanitizers make each one with variables slow.
void Board::spend(int64_t ns) {
    int64_t to = now + ns;
    if (!events_.empty() && events_.begin()->first <= to) happenUntil(to);
    if (to > now) now = to;
    if (isrDue && !irqOff) interruptDue();
    if (!toBoard.atRest() || !baud) receiveUart();
    if (!fifo.empty() && !irqOff && now - heardAtNs > 30000000000 / baud) uartInterrupt();   // a pause of two bytes
}

void Board::happenUntil(int64_t ns) {
    while (!events_.empty() && events_.begin()->first <= ns) {
        auto e = *events_.begin();
        events_.erase(events_.begin());
        if (e.first > now) now = e.first;
        e.second();
    }
}

void Board::start(uint32_t microsFrom) {
    static const std::vector<char> data = copyOf(memoryOf(0)), bss = copyOf(memoryOf(1));   // as the first start finds them
    restore(memoryOf(0), data);
    restore(memoryOf(1), bss);
    inLoader = false;
    cpuMhz = 80;
    baud = 0;
    for (Pin& p : pins) p = Pin();
    isr = nullptr;
    irqOff = isrDue = false;
    fifo.clear();
    tx.clear();
    fromBoard.recall(now);
    ring.clear();
    ringSize = 256;
    rpos = wpos = 0;
    resetChip();
    noiseReads = 0;
    bootNs = now;
    microsFrom_ = microsFrom;
    spend(100000000);   // about
    preloop_update_frequency();
    setup();
}

void Board::runTo(int64_t ns) {
    try {
        while (now < ns && !inLoader) {
            work(12000);   // from one loop() to the next, through the core and the SDK
            preloop_update_frequency();
            loop();
        }
    } catch (const Loader&) {
        inLoader = true;
    }
    if (inLoader && now < ns) now = ns;
}

unsigned Board::inMemory(const uint8_t* bytes, size_t n) const {
    unsigned count = 0;
    for (int which : {0, 1}) {
        std::vector<char> v = copyOf(memoryOf(which));
        count += countOf(v.data(), v.size(), bytes, n);
    }
    std::vector<uint8_t> twice(ring);   // it goes round
    twice.insert(twice.end(), ring.begin(), ring.begin() + (long)std::min(n, ring.size()));
    return count + countOf((const char*)twice.data(), twice.size(), bytes, n);
}

// ---- pins and the interrupt ----

bool Board::pinHigh(int pin) const {
    const Pin& p = pins[pin];
    return p.output ? p.latch : pin == kReset;   // pulled up on the board
}

void Board::setPin(int pin, bool high) {
    bool before = pinHigh(pin);
    pins[pin].latch = high;
    if (pin == kTxEn && !before && pinHigh(pin)) ++txEnHigh;
    if (pin == kReset && before && !pinHigh(pin)) resetChip();
}

void Board::setMode(int pin, bool output) {
    bool before = pinHigh(pin);
    pins[pin].output = output;
    if (pin == kTxEn && !before && pinHigh(pin)) ++txEnHigh;
    if (pin == kReset && before && !pinHigh(pin)) resetChip();
}

void Board::dio1(bool high) {
    bool rises = high && !dio1High;
    dio1High = high;
    if (!rises || !isr) return;
    if (missEdge) {
        missEdge = false;
        return;
    }
    isrDue = true;
    if (!irqOff) interruptDue();
}

void Board::interruptDue() {
    isrDue = false;
    if (!isr) return;
    now += 3000 * 80 / cpuMhz;   // into the core's handler
    isr();
}

// ---- the UART ----

int64_t Board::say(const uint8_t* data, size_t n, uint32_t speed) {
    for (size_t i = 0; i < n; ++i) toBoard.send(now, data[i], speed);
    return toBoard.freeNs();
}

void Board::receiveUart() {
    uint8_t b;
    while (baud && toBoard.hear(now, baud, &b)) {
        ++received;
        heardAtNs = now;
        if (fifo.size() < kFifo) fifo.push_back(b);
        else ++lost;
        if (fifo.size() >= kRxInterrupt && !irqOff) uartInterrupt();
    }
    if (!baud) toBoard.deafUntil(now);
}

void Board::uartInterrupt() {
    for (uint8_t b : fifo) {
        size_t next = (wpos + 1) % ringSize;
        if (next == rpos) {   // the core drops the oldest
            rpos = (rpos + 1) % ringSize;
            ++lost;
        }
        ring[wpos] = b;
        wpos = next;
    }
    fifo.clear();
}

size_t Board::txWaiting() const {
    size_t n = 0;
    for (size_t i = tx.size(); i && tx[i - 1].at > now; --i) ++n;
    return n;
}

void Board::setBaud(uint32_t to) {
    receiveUart();
    if (baud && fromBoard.freeNs() > now) fail("the UART's speed changed with bytes in it");
    baud = to;
    speedAtNs = now;
}

// ---- the radio ----

void Board::resetChip() {
    chip = Chip();
    chip.busyToNs = now + 300000;
    dio1(false);
}

void Board::command(const uint8_t* out, uint8_t* in, size_t n) {
    std::vector<uint8_t> o(out, out + n);
    if (!pinHigh(kReset)) fail("SPI while the radio is in reset");
    if (pinHigh(kNss)) fail("SPI without NSS");
    if (pinHigh(kTxEn)) fail("SPI with TXEN high");
    if (!spiHz || spiHz > 18000000) fail("SPI speed");
    int64_t at = now;
    spend((int64_t)(8e9 * (double)n / spiHz) + 1500 * 80 / cpuMhz);
    ++commands[o[0]];
    if (radio != Radio::Works) {
        memset(in, radio == Radio::ReadsOnes ? 0xFF : 0, n);
        return;
    }
    memset(in, 0x40, n);
    if (at < chip.busyToNs) fail("SPI while BUSY");
    int64_t busyNs = 1000;
    auto is = [&](std::initializer_list<uint8_t> want) { return o == std::vector<uint8_t>(want); };
    switch (o[0]) {
    case 0x80:   // SetStandby, RC
        if (!is({0x80, 0})) fail("SetStandby");
        chip.rx = chip.modemRx = false;
        busyNs = 20000;
        break;
    case 0x82:   // SetRx, one packet, no timeout
        if (!is({0x82, 0, 0, 0}) || !chip.setUp || !chip.sf5 || !chip.sensitive || !chip.implicit8 || chip.irq) fail("SetRx");
        if (!pinHigh(kRxEn)) fail("listens without RXEN");
        chip.rx = true;
        chip.rxFromNs = now + 60000;
        busyNs = 60000;
        break;
    case 0x86:
        if (n != 4 || chip.rx) fail("SetRfFrequency");
        chip.steps = (uint32_t)o[1] << 16 | (uint32_t)o[2] << 8 | o[3];
        break;
    case 0x8A:
        if (!is({0x8A, 1})) fail("SetPacketType");
        chip.lora = true;
        break;
    case 0x8B:   // SF5, 812.5 kHz, 4/6 long interleaving
        if (!is({0x8B, 0x50, 0x18, 0x06}) || !chip.lora) fail("SetModulationParams");
        chip.setUp = true;
        break;
    case 0x8C:   // 12 symbols, implicit header, 8 bytes, no CRC
        if (n != 8 || o[1] != 0x16 || o[2] != 0x80 || o[3] != 8 || o[4] != 0) fail("SetPacketParams");
        chip.implicit8 = true;
        chip.invertIq = o[5] == 0x00;
        break;
    case 0x8D:
        chip.irqMask = (uint16_t)(o[1] << 8 | o[2]);
        chip.dio1Mask = (uint16_t)(o[3] << 8 | o[4]);
        break;
    case 0x8F:
        if (!is({0x8F, 0, 0})) fail("SetBufferBaseAddress");
        break;
    case 0x96:
        break;
    case 0x97:
        chip.irq &= (uint16_t)~(o[1] << 8 | o[2]);
        if (!(chip.irq & chip.dio1Mask)) dio1(false);
        break;
    case 0x18:   // the two registers of the air's facts, only
        if (n == 4 && o[1] == 0x09 && o[2] == 0x25) chip.sf5 = o[3] == 0x1E;
        else if (n == 4 && o[1] == 0x08 && o[2] == 0x91) chip.sensitive = o[3] == 0xE5;
        else fail("WriteRegister");
        break;
    case 0x19:
        if (n != 5) fail("ReadRegister");
        else in[4] = o[1] == 0x09 && o[2] == 0x25 ? (chip.sf5 ? 0x1E : 0) : o[1] == 0x08 && o[2] == 0x91 ? 0x25 : 0;
        break;
    case 0x1B:
        if (chip.rx) fail("ReadBuffer while it receives");
        for (size_t i = 3; i < n; ++i) in[i] = chip.buffer[o[1] + i - 3];
        break;
    default: {
        char text[40];
        snprintf(text, sizeof text, "SPI command %02X", o[0]);
        fail(text);
    }
    }
    chip.busyToNs = now + busyNs;
}

void Board::packet(uint32_t hz, bool invertIq, int64_t startNs, int64_t endNs, const uint8_t bytes[8]) {
    std::vector<uint8_t> b(bytes, bytes + 8);
    events_.emplace(endNs, [=] {
        // It needs half of the preamble's 12 symbols of 39 us.
        if (!chip.rx || chip.rxFromNs > startNs + 240000 || chip.invertIq != invertIq || radio != Radio::Works) return;
        if (channelHz() + 100 < hz || channelHz() > hz + 100) return;
        std::copy(b.begin(), b.end(), chip.buffer);
        chip.rx = false;
        ++heardOnAir;
        chip.irq |= 2 & chip.irqMask;
        if (chip.irq & chip.dio1Mask) dio1(true);
    });
}

void Board::loraPacket(const uint8_t* data, size_t n, float rssi, float snr, bool crcRight) {
    if (!chip.modemRx) return;
    lastLora.assign(data, data + n);
    lastRssi = rssi, lastSnr = snr, lastCrc = crcRight;
    dio1(true);
}

void Board::call(const char* format, ...) {
    char text[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    calls.push_back({now, text});
}

}  // namespace rx

using rx::board;

// ---- Arduino.h ----
// How long each takes is counted in the built program's instructions, about.

void pinMode(uint8_t pin, uint8_t mode) { board.work(500), board.setMode(pin, mode == OUTPUT); }
void digitalWrite(uint8_t pin, uint8_t level) { board.work(1000), board.setPin(pin, level); }
int digitalRead(uint8_t pin) {
    board.work(800);
    if (pin == rx::kDio1) return board.dio1High;
    if (pin == rx::kBusy) return board.radio == rx::Radio::BusyStuck || (board.radio == rx::Radio::Works && board.now < board.chip.busyToNs);
    return board.pinHigh(pin);
}
void attachInterrupt(uint8_t pin, void (*isr)(), int mode) {
    if (pin != rx::kDio1 || mode != RISING) board.fail("attachInterrupt");
    board.isr = isr;
}
void detachInterrupt(uint8_t pin) {
    if (pin == rx::kDio1) board.isr = nullptr;
}
void noInterrupts() { board.irqOff = true; }
void interrupts() {
    board.irqOff = false;
    board.spend(0);
}
unsigned long micros() {
    board.work(1000);
    return board.microsNow();
}
unsigned long millis() {
    board.work(2400);
    return (uint32_t)((board.now - board.bootNs) / 1000000);
}
void delay(unsigned long ms) { board.spend((int64_t)ms * 1000000); }
void delayMicroseconds(unsigned us) { board.spend((int64_t)us * 1000); }
extern "C" bool system_update_cpu_freq(unsigned char mhz) {
    board.cpuMhz = mhz;
    return true;
}
void EspClass::rebootIntoUartDownloadMode() {
    // esptool speaks to the ROM from here on.
    if (board.fromBoard.freeNs() > board.now) board.fail("the loader began with bytes in the UART");
    throw rx::Loader();
}

size_t HardwareSerial::setRxBufferSize(size_t n) { return board.ringSize = n; }
size_t HardwareSerial::getRxBufferSize() { return board.ringSize; }
void HardwareSerial::begin(unsigned long baud) {
    board.ring.assign(board.ringSize, 0);
    board.toBoard.deafUntil(board.now);
    board.setBaud((uint32_t)baud);
}
void HardwareSerial::updateBaudRate(unsigned long baud) { board.setBaud((uint32_t)baud); }
int HardwareSerial::available() {
    board.work(2000);
    return (int)((board.wpos + board.ringSize - board.rpos) % board.ringSize + board.fifo.size());
}
int HardwareSerial::read() {
    board.work(1200);
    if (board.rpos == board.wpos) {
        if (board.fifo.empty()) return -1;
        uint8_t b = board.fifo.front();
        board.fifo.erase(board.fifo.begin());
        return b;
    }
    uint8_t b = board.ring[board.rpos];
    board.rpos = (board.rpos + 1) % board.ringSize;
    return b;
}
size_t HardwareSerial::peekAvailable() {
    board.uartInterrupt();
    return board.wpos < board.rpos ? board.ringSize - board.rpos : board.wpos - board.rpos;
}
const char* HardwareSerial::peekBuffer() { return (const char*)board.ring.data() + board.rpos; }
int HardwareSerial::availableForWrite() { return (int)(rx::kFifo - board.txWaiting()); }
size_t HardwareSerial::write(const uint8_t* data, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        board.work(700);
        while (board.txWaiting() >= 127) board.spend(1000);
        board.tx.push_back({board.fromBoard.send(board.now, data[i], board.baud), data[i]});
        if (board.tx.size() > 1000) board.tx.erase(board.tx.begin(), board.tx.begin() + 500);
    }
    return n;
}
void HardwareSerial::flush() {
    while (board.txWaiting()) board.spend(500);
    delayMicroseconds(10 * 1000000 / board.baud + 1);
}

// ---- SPI.h ----

void SPIClass::begin() { board.spiHz = 1000000; }
void SPIClass::beginTransaction(SPISettings s) {
    if (!s.right) board.fail("SPI mode");
    board.spiHz = s.hz;
}
void SPIClass::transferBytes(const uint8_t* out, uint8_t* in, uint32_t n) {
    if (((uintptr_t)out | (uintptr_t)in) & 3) board.fail("SPI buffer not aligned");
    board.command(out, in, n);
}

// ---- RadioLib.h ----

Module::Module(int cs, int irq, int rst, int busy) {
    if (cs != rx::kNss || irq != rx::kDio1 || rst != rx::kReset || busy != rx::kBusy) board.fail("the radio's pins");
}
void SX1280::pins(int rx, int tx) {
    if (rxEn_ < 0) return;
    board.setPin(rxEn_, rx), board.setPin(txEn_, tx);
}
int16_t SX1280::begin(float mhz, float bwKhz, uint8_t sf, uint8_t cr, uint8_t syncWord, int8_t dbm, uint16_t preamble) {
    int16_t r = board.radio == rx::Radio::Works ? RADIOLIB_ERR_NONE : RADIOLIB_ERR_SPI_CMD_TIMEOUT;
    board.call("begin %.3f %.3f %u %u %02x %d %u = %d", mhz, bwKhz, sf, cr, syncWord, dbm, preamble, r);
    board.spiHz = 2000000;
    board.setPin(rx::kNss, true), board.setMode(rx::kNss, true);
    board.setMode(rx::kReset, true);
    board.setPin(rx::kReset, false);
    delay(1);
    board.setPin(rx::kReset, true);
    pins(0, 0);
    delay(!r ? 2 : board.radio == rx::Radio::BusyStuck ? 3000 : 100);
    return r;
}
void SX1280::setRfSwitchPins(uint32_t rxEn, uint32_t txEn) {
    board.call("setRfSwitchPins %u %u", rxEn, txEn);
    rxEn_ = (int)rxEn, txEn_ = (int)txEn;
    board.setMode(rxEn_, true), board.setMode(txEn_, true);
}
void SX1280::setDio1Action(void (*isr)()) {
    board.call("setDio1Action");
    attachInterrupt(rx::kDio1, isr, RISING);
}
int16_t SX1280::startReceive() {
    int16_t r = board.radio == rx::Radio::Works ? RADIOLIB_ERR_NONE : RADIOLIB_ERR_SPI_CMD_TIMEOUT;
    board.call("startReceive = %d", r);
    delayMicroseconds(300);
    board.dio1(false);
    pins(1, 0);
    board.chip.modemRx = !r;
    return r;
}
int16_t SX1280::transmit(const uint8_t* data, size_t n) {
    int16_t r = board.transmitWorks ? RADIOLIB_ERR_NONE : RADIOLIB_ERR_SPI_CMD_TIMEOUT;
    std::string hex;
    char two[3];
    for (size_t i = 0; i < n; ++i) snprintf(two, sizeof two, "%02x", data[i]), hex += two;
    board.call("transmit %s = %d", hex.c_str(), r);
    board.chip.modemRx = false;
    board.dio1(false);
    pins(0, 1);
    delayMicroseconds((unsigned)(2000 + 70 * n));
    board.dio1(true);
    pins(0, 0);
    board.dio1(false);
    return r;
}
size_t SX1280::getPacketLength() {
    board.call("getPacketLength = %zu", board.lastLora.size());
    delayMicroseconds(40);
    return board.lastLora.size();
}
int16_t SX1280::readData(uint8_t* data, size_t n) {
    int16_t r = board.lastCrc ? RADIOLIB_ERR_NONE : RADIOLIB_ERR_CRC_MISMATCH;
    board.call("readData %zu = %d", n, r);
    delayMicroseconds((unsigned)(150 + 4 * n));
    board.dio1(false);
    memcpy(data, board.lastLora.data(), std::min(n, board.lastLora.size()));
    return r;
}
float SX1280::getRSSI() {
    board.call("getRSSI = %.1f", board.lastRssi);
    delayMicroseconds(60);
    return board.lastRssi;
}
float SX1280::getSNR() {
    board.call("getSNR = %.2f", board.lastSnr);
    delayMicroseconds(60);
    return board.lastSnr;
}
float SX1280::getRSSI(bool packet) {
    float r = -100.5f + (float)(board.noiseReads++ * 7 % 23) / 2;
    board.call("getRSSI %d = %.1f", packet, r);
    delayMicroseconds(40);
    return r;
}
