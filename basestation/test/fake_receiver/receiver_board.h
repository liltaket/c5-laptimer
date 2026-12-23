// The receiver board (ESP8285 and SX1280) on a virtual clock, running the
// real program of modem/src/: link that between program_begin.cpp and
// program_end.cpp, with receiver_board.cpp and -I test/fake_receiver.
// There is one board, as the program's variables are.
//
//   rx::board.start();                          power on, or a restart
//   rx::board.say(frame, n, modem::kBaud);      to its UART
//   rx::board.packet(...);                      on the air, for its follow mode
//   rx::board.loraPacket(...);                  for the modem
//   rx::board.run(1000);                        microseconds
//   while (rx::board.hear(baud, &b)) ...        from its UART, at that speed
//
// The clock goes on with what the program does: what waits or moves bytes
// takes its real time, the rest a guess at the code's. The radio is one chip
// with two fronts: the SPI commands (the follow mode's driver) and RadioLib's
// calls (the modem). SPI commands that no receiver needs are failures.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "uart_wire.h"

namespace rx {

enum class Radio { Works, BusyStuck, ReadsZero, ReadsOnes };   // the last three: dead, each its own way

struct Board {
    // ---- drive it ----
    void start(uint32_t microsFrom = 0);   // micros() begins there; the clock below goes on
    // Runs loop() for so long, or until the program is in the ROM loader.
    void run(int64_t us) { runTo(now + us * 1000); }
    void runTo(int64_t ns);
    int64_t now = 0;                       // ns, never set back

    // Bytes to its UART, behind those on their way. When the last has ended.
    int64_t say(const uint8_t* data, size_t n, uint32_t baud);
    // The next byte from it, as heard at this speed.
    bool hear(uint32_t atBaud, uint8_t* b, int64_t* at = nullptr) { return fromBoard.hear(now, atBaud, b, at); }
    UartWire toBoard, fromBoard;

    // A LoRa packet at 500 Hz's settings, at times from now on.
    void packet(uint32_t hz, bool invertIq, int64_t startNs, int64_t endNs, const uint8_t bytes[8]);
    // One for the modem that ends now.
    void loraPacket(const uint8_t* data, size_t n, float rssi, float snr, bool crcRight = true);

    Radio radio = Radio::Works;
    bool transmitWorks = true;
    bool missEdge = false;                 // the next of DIO1 gives no interrupt
    int64_t codeTimes = 1;                 // the code takes so many times as long: for long waits

    // ---- what it did ----
    bool inLoader = false;
    int cpuMhz = 80;
    uint32_t baud = 0;                     // its UART's
    int64_t speedAtNs = 0;                 // since when
    bool pinHigh(int pin) const;
    unsigned txEnHigh = 0;                 // times that the transmit pin went high
    struct Call {
        int64_t atNs;
        std::string what;                  // "name arguments = result"
    };
    std::vector<Call> calls;               // RadioLib's
    std::map<uint8_t, unsigned> commands;  // SPI, by their first byte
    std::string wrong;                     // what no program may do; empty is good
    size_t received = 0, lost = 0;         // bytes from its UART's line, and those that found no room
    unsigned heardOnAir = 0;               // packets that the chip received in the follow mode
    bool listens() const { return chip.rx; }
    uint32_t channelHz() const { return (uint32_t)((((uint64_t)chip.steps * 52000000) + (1 << 17)) >> 18); }
    int64_t bootNs = 0;
    uint32_t microsNow() const { return microsFrom_ + (uint32_t)((now - bootNs) / 1000); }

    // How many times bytes are in the program's variables and the core's
    // receive buffer.
    unsigned inMemory(const uint8_t* bytes, size_t n) const;

    // ---- for the fakes of Arduino.h, SPI.h and RadioLib.h ----
    void spend(int64_t ns);                // the clock goes on, and what falls due happens
    void work(int64_t nsAt80Mhz) { spend(nsAt80Mhz * codeTimes * 80 / cpuMhz); }
    void fail(const std::string& what) { wrong += what + "; "; }
    void call(const char* format, ...) __attribute__((format(printf, 2, 3)));
    void receiveUart();
    void uartInterrupt();                  // the core's: FIFO to buffer
    void setBaud(uint32_t to);
    size_t txWaiting() const;              // in the UART's FIFO
    void setPin(int pin, bool high);
    void setMode(int pin, bool output);
    void dio1(bool high);
    void interruptDue();
    void command(const uint8_t* out, uint8_t* in, size_t n);
    void resetChip();

    struct Pin {
        bool latch = false, output = false;
    } pins[17];
    void (*isr)() = nullptr;
    bool irqOff = false, isrDue = false, dio1High = false;

    std::vector<uint8_t> fifo, ring;
    int64_t heardAtNs = 0;                 // the last byte into the FIFO
    size_t ringSize = 256, rpos = 0, wpos = 0;
    struct Queued {
        int64_t at;
        uint8_t b;
    };
    std::vector<Queued> tx;

    uint32_t spiHz = 0;
    struct Chip {
        bool lora = false, setUp = false, sf5 = false, sensitive = false, implicit8 = false, invertIq = false;
        bool rx = false;                   // receives one packet
        bool modemRx = false;              // RadioLib's startReceive()
        int64_t rxFromNs = 0, busyToNs = 0;
        uint32_t steps = 0;
        uint16_t irqMask = 0, dio1Mask = 0, irq = 0;
        uint8_t buffer[256] = {};
    } chip;
    std::vector<uint8_t> lastLora;
    float lastRssi = 0, lastSnr = 0;
    bool lastCrc = true;
    unsigned noiseReads = 0;
    int64_t airEndNs = 0;

private:
    uint32_t microsFrom_ = 0;
    std::multimap<int64_t, std::function<void()>> events_;
    void happenUntil(int64_t ns);
};
extern Board board;

}  // namespace rx
