// The modem's radio library: it writes down each call, takes about as long
// and moves the amplifier's pins as RadioLib 7.1.2 does.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define RADIOLIB_ERR_NONE 0
#define RADIOLIB_ERR_UNKNOWN (-1)
#define RADIOLIB_ERR_CRC_MISMATCH (-7)
#define RADIOLIB_ERR_SPI_CMD_TIMEOUT (-705)
#define RADIOLIB_SX128X_SYNC_WORD_PRIVATE 0x12
#define RADIOLIB_SX128X_MAX_PACKET_LENGTH 255

struct Module {
    Module(int cs, int irq, int rst, int busy);
};
class SX1280 {
public:
    SX1280(Module* m) : module_(m) {}
    int16_t begin(float mhz, float bwKhz, uint8_t sf, uint8_t cr, uint8_t syncWord, int8_t dbm, uint16_t preamble);
    void setRfSwitchPins(uint32_t rxEn, uint32_t txEn);
    void setDio1Action(void (*isr)());
    int16_t startReceive();
    int16_t transmit(const uint8_t* data, size_t n);
    size_t getPacketLength();
    int16_t readData(uint8_t* data, size_t n);
    float getRSSI();
    float getSNR();
    float getRSSI(bool packet);

private:
    void pins(int rx, int tx);
    Module* module_;
    int rxEn_ = -1, txEn_ = -1;
};
