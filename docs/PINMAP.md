# Pin map (ESP32-C5HF4)

| GPIO | Use | Notes |
|---|---|---|
| 0 | GPS time pulse | |
| 1 | PoE voltage sense | ADC1 channel 0, divider 200k/10k |
| 2 | SPI MISO | shared by W5500 and SX1281 |
| 3 | WS2812B data | 17 LEDs |
| 4 | AT2401C TXEN | 2.4 GHz amplifier, transmit |
| 5 | AT2401C RXEN | 2.4 GHz amplifier, receive |
| 6 | SPI SCK | |
| 7 | SPI MOSI | strapping pin |
| 8 | W5500 interrupt | |
| 9 | W5500 reset | |
| 10 | W5500 chip select | |
| 11 | I2C SDA | BQ25895 charger, address 0x6A. Also UART0 TX |
| 12 | Buzzer | PWM about 2.7 kHz. Also UART0 RX |
| 13, 14 | USB D-, D+ | USB Serial/JTAG |
| 15 | UART to GPS RXD | |
| 23 | SX1281 chip select | |
| 24 | SX1281 BUSY | |
| 25 | SX1281 DIO1 | strapping pin |
| 26 | SX1281 reset | strapping pin |
| 27 | UART from GPS TXD | strapping pin |
| 28 | I2C SCL | boot strap: low at reset enters download mode |

The 5.8 GHz timing antenna is on the chip's `ANT_5G` pin. The chip's 2.4 GHz
antenna pin is not connected, so there is no 2.4 GHz Wi-Fi or Bluetooth.

The SX1281 runs from its LDO (`DCC_SW` is not connected) and takes a 52 MHz
TCXO.
