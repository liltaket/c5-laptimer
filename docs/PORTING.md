# Moving the timer firmware to this board

[liltaket/esp32-c5-laprf-timer](https://github.com/liltaket/esp32-c5-laprf-timer)
was written for the Waveshare ESP32-C5-Zero. **Do not flash it on this board
unchanged.** Found by reading its source at commit `a42d261` against the
[pin map](PINMAP.md), and how [`firmware/`](../firmware/) deals with each:

| In the firmware | On this board | Change | In `firmware/` |
|---|---|---|---|
| FPVGate UART link: RX on GPIO4, TX on GPIO5 (`node.cpp`) | the 2.4 GHz amplifier's TXEN and RXEN | **remove the link or move it.** An idle UART line is high, which switches the amplifier on | removed, with the S3 update over it |
| ESP-IDF console on UART0 (`sdkconfig.defaults`) | GPIO11 is the charger's SDA, GPIO12 the buzzer | turn the UART console off | `CONFIG_ESP_CONSOLE_NONE`; the log is at `/log` |
| `C5MK_EXTERNAL_ANTENNA` drives GPIO26 | the SX1281 reset line | do not set it; the antenna here is chosen in hardware | removed |
| nothing drives GPIO4 and GPIO5 low | amplifier control | drive both low first thing at boot | `c5lt::safePins()` (`board_init.cpp`) |
| no charger code | BQ25895 with unprotected cells | set the charge limits and cut off at low voltage | `power.cpp`, in every mode |

The board test firmware's [`power.cpp`](https://github.com/liltaket/c5-laptimer/blob/2b05d58/test-firmware/src/power.cpp) and
[`sx1281.cpp`](https://github.com/liltaket/c5-laptimer/blob/2b05d58/test-firmware/src/sx1281.cpp) (removed; the links go to commit `2b05d58`)
were the starting points for the last two.

`firmware/` also leaves out the fork's USB console with its research
commands, the RotorHazard USB node and LapRF over USB: LapRF goes over TCP.

## Keeping the Ethernet update

The board test firmware took new firmware over Ethernet (`POST /update`, see
[`ota.cpp`](https://github.com/liltaket/c5-laptimer/blob/2b05d58/test-firmware/src/ota.cpp)). For the timer firmware to keep
that, it needs the same three things, which `firmware/` has:

- the two-slot [`partitions.csv`](https://github.com/liltaket/c5-laptimer/blob/2b05d58/test-firmware/partitions.csv), and
  `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`;
- the `/update` handlers, or the timer's own equivalent (`firmware/src/eth.cpp`);
- a call to `esp_ota_mark_app_valid_cancel_rollback()` once it works (the test
  firmware called it when it has a network address and its web server is up;
  the timer does the same, see `firmware/src/boot_policy.h`).

Without the last one, a timer firmware sent over Ethernet runs once and the
bootloader returns to the previous firmware at the next reset.
