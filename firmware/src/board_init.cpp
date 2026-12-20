// C5 lap timer board: safe pin states and the shared SPI bus.
#include <initializer_list>

#include "board.h"
#include "c5lt.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"

namespace c5lt {

void safePins() {
    // AT2401C TXEN/RXEN low: amplifier off. A floating or high pin could
    // switch its transmit path on (docs/PORTING.md).
    gpio_config_t out = {};
    out.pin_bit_mask = (1ULL << board::kLoraTxen) | (1ULL << board::kLoraRxen) | (1ULL << board::kLoraNss) |
                       (1ULL << board::kEthCs);
    out.mode = GPIO_MODE_OUTPUT;
    gpio_set_level((gpio_num_t)board::kLoraTxen, 0);
    gpio_set_level((gpio_num_t)board::kLoraRxen, 0);
    // Both chip selects high: each chip stays off the shared SPI bus until
    // its driver takes it over.
    gpio_set_level((gpio_num_t)board::kLoraNss, 1);
    gpio_set_level((gpio_num_t)board::kEthCs, 1);
    gpio_config(&out);
    gpio_set_level((gpio_num_t)board::kLoraTxen, 0);
    gpio_set_level((gpio_num_t)board::kLoraRxen, 0);
    gpio_set_level((gpio_num_t)board::kLoraNss, 1);
    gpio_set_level((gpio_num_t)board::kEthCs, 1);
}

void spiBus() {
    spi_bus_config_t bus = {};
    bus.sclk_io_num = board::kSpiSck;
    bus.mosi_io_num = board::kSpiMosi;
    bus.miso_io_num = board::kSpiMiso;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
    // The W5500 driver registers its interrupt through the GPIO ISR service.
    gpio_install_isr_service(0);
    // The default pad drive (CAP_2) gives SPI errors to the W5500 on this
    // board from 8 MHz up; full drive runs error-free at 40 MHz.
    for (int pin : {board::kSpiSck, board::kSpiMosi, board::kEthCs, board::kLoraNss})
        gpio_set_drive_capability((gpio_num_t)pin, GPIO_DRIVE_CAP_3);
}

}  // namespace c5lt
