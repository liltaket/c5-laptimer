// As much of the ESP8266's Arduino core as the receiver board's program
// uses, on the virtual board of receiver_board.h.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define IRAM_ATTR
enum { LOW = 0, HIGH = 1 };
enum { INPUT = 0, OUTPUT = 1 };
enum { RISING = 1 };

void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t level);
int digitalRead(uint8_t pin);
inline int digitalPinToInterrupt(int pin) { return pin; }
void attachInterrupt(uint8_t pin, void (*isr)(), int mode);
void detachInterrupt(uint8_t pin);
void interrupts();
void noInterrupts();
unsigned long millis();
unsigned long micros();
void delay(unsigned long ms);
void delayMicroseconds(unsigned us);

// The UART with its FIFOs, and the buffer that the core's interrupt fills.
class HardwareSerial {
public:
    size_t setRxBufferSize(size_t n);
    size_t getRxBufferSize();
    void begin(unsigned long baud);
    void updateBaudRate(unsigned long baud);
    int available();
    int read();
    size_t peekAvailable();
    const char* peekBuffer();
    int availableForWrite();
    size_t write(const uint8_t* data, size_t n);
    void flush();
};
extern HardwareSerial Serial;

struct EspClass {
    [[noreturn]] void rebootIntoUartDownloadMode();
};
extern EspClass ESP;

void setup();
void loop();
