#pragma once
#include <stdint.h>
enum { MSBFIRST = 1, SPI_MODE0 = 0 };
struct SPISettings {
    SPISettings(uint32_t clockHz, uint8_t order, uint8_t mode) : hz(clockHz), right(order == MSBFIRST && mode == SPI_MODE0) {}
    uint32_t hz;
    bool right;
};
struct SPIClass {
    void begin();
    void beginTransaction(SPISettings s);
    void transferBytes(const uint8_t* out, uint8_t* in, uint32_t n);
};
extern SPIClass SPI;
