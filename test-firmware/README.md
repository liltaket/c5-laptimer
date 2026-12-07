# Board test firmware

Checks every part of the C5 lap timer board over USB, and shows the results on
the LEDs and on a web page. After the first USB flash, new firmware can also be
sent over Ethernet.

**It has not been run on a board yet.** It builds, and the radio's transmit
limits and the small pure functions are tested on a PC. The Ethernet update has
not been tried either: keep USB within reach the first time.

## Before you power it

- **Never connect USB to a computer while PoE is plugged in.** The PoE input is
  not isolated from board ground. On PoE, read the results from the web page.
- **The battery cells have no protection board.** Check polarity, and that both
  cells are at the same voltage, before fitting them.
- **Connect an antenna to the 2.4 GHz U.FL connector (RF1)** before running the
  transmit test. No other test transmits on 2.4 GHz.

## Flash and run

```sh
cd test-firmware
pio run -t upload
pio device monitor
```

Uses [PlatformIO](https://platformio.org/); the first build downloads
ESP-IDF 5.5.1. Pick the port with `--upload-port` if several are connected.
There is only a reset button. If the board does not accept a flash, pull GPIO28
low while pressing reset.

The first flash has to be over USB: it installs the bootloader and the
partition table with two app slots that the Ethernet update needs.

Without PlatformIO, flash the files from a build with esptool:

```sh
esptool.py --chip esp32c5 write_flash 0x2000 bootloader.bin 0x8000 partitions.bin \
    0xf000 ota_data_initial.bin 0x20000 firmware.bin
```

At boot it runs the checks that need no action. Then type `guided` to go
through everything, or `help` for the single commands.

## The tests

| LED | Test | What it checks | Needs |
|---|---|---|---|
| 1 | Chip | ESP32-C5, 4 MB flash, reset reason | |
| 2 | Charger | BQ25895 on I2C; battery, system and input voltage, charge state, faults | battery for a full pass |
| 3 | PoE input | voltage on the sense divider | PoE, with USB unplugged |
| 4 | LEDs | all 17: red, green, blue, white, then one at a time | your eyes |
| 5 | Buzzer | three tones | your ears |
| 6 | GPS | NMEA in, and a command answered (both wires) | open sky for a fix |
| 7 | GPS pulse | pulse input; timer clock error in ppm against GPS | a satellite fix |
| 8 | Ethernet | W5500, link, DHCP, ping to the gateway | network cable |
| 9 | LoRa receive | SX1281 SPI, reset, BUSY; noise level with the receive amplifier on and off | |
| 10 | LoRa send | five packets; TxDone and the DIO1 wire | **antenna on RF1** |
| 11 | 5.8 GHz | I/Q capture runs; level on R1 to R8; speed of the 8-channel scan | |
| 12 | VTX signal | a nearby VTX lifts its channel by at least 15 dB | a VTX |
| 13 | Lap pass | pass detection with lap times, beep and flash on each | a quad |

LED colours: blue running, green pass, amber warning or waiting for something,
red fail, off not run. LEDs 14 to 17 are only used by the LED test.

The reset button is checked by pressing it: the board restarts and beeps.

LoRa send passing means the radio chip finished the packets. It does not
measure what leaves the antenna. For that, flash a second board and run
`lora-listen`, or use a spectrum analyser or SDR at 2440 MHz.

## How the 2.4 GHz amplifier is protected

The SX1281 can put out +13 dBm. The AT2401C amplifier behind it takes at most
+5 dBm on its input. The firmware therefore:

- sends at **-18 dBm** by default (the radio's lowest) and refuses anything
  above **-10 dBm**, 15 dB under the amplifier's limit;
- checks the limit again where the power command is built;
- turns the amplifier's transmit path on only after the radio has accepted the
  power setting, and off straight after the packet;
- never uses the continuous-wave, continuous-preamble or auto-transmit modes;
- resets the radio to idle after every 2.4 GHz test;
- transmits only on `lora-tx antenna` or after typing `antenna` in `guided`.

These rules are in [`src/sx1281.cpp`](src/sx1281.cpp) and tested against a
simulated radio, including a dead SPI bus and a refused power setting:

```sh
./test/run.sh
```

## Battery and charger settings

The firmware turns off the charger's I2C watchdog, sets 1024 mA charge current,
limits the input to 500 mA unless PoE is present, and disconnects the battery
(ship mode) after about 20 s below 3.3 V when running from it. Plugging in
power wakes it.

## Web page

With a network cable in, the board prints its address and serves the result
table at `http://<address>/`. No test can be started and nothing can be
transmitted from the network.

## Update over Ethernet

Once the board runs this firmware (flashed over USB once), later builds can be
sent over the network, also on PoE with USB unplugged:

```sh
pio run
./eth-upload.sh <address>                 # sends .pio/build/c5laptimer_test/firmware.bin
# or
curl --data-binary @firmware.bin http://<address>/update
```

or open `http://<address>/update` in a browser and pick `firmware.bin`.

The board writes the image to its other app slot, checks it (image header,
chip type and checksum) before switching, and restarts. A wrong or damaged file
is refused and the old firmware keeps running.

The new firmware starts on trial. It is kept once it has an address on the
network again; if it crashes or never gets there, the next reset (button or
power) goes back to the previous firmware. A firmware that does not confirm
itself this way, such as the timer firmware today, is rolled back after its
first reset: flash those over USB, or see
[docs/PORTING.md](../docs/PORTING.md).

> [!WARNING]
> The upload has no password. Anyone on the same network can replace the
> firmware. Use it on your own network only, not at an event's shared one.
