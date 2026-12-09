# C5 lap timer

Firmware for a single-board 5.8 GHz FPV lap timer built around an ESP32-C5,
with Ethernet and PoE, GPS, a 2.4 GHz LoRa radio, 17 status LEDs, a buzzer and
a battery charger.

| Folder | What | State |
|---|---|---|
| [`firmware/`](firmware/) | The real timer firmware | not started |

The real firmware will be built on
[liltaket/esp32-c5-laprf-timer](https://github.com/liltaket/esp32-c5-laprf-timer),
a fork of [FPVGate C5MK](https://github.com/LouisHitchcock/FPVGateC5MK).
Read [docs/PORTING.md](docs/PORTING.md) before flashing that firmware on this
board: its default pins drive the 2.4 GHz amplifier.

## Licence

[CC BY-NC-SA 4.0](LICENSE), the licence of FPVGate C5MK, whose code the timer
firmware is built on (copyright Louis Hitchcock; the fork at commit `a42d261`).
The board test firmware that used to be here is in this repository's history,
commit [`2b05d58`](https://github.com/liltaket/c5-laptimer/tree/2b05d58/test-firmware).
Non-commercial use only. The board design is not part of this repository.
