# Wireless gate base station

A base station that controls the timer and collects its passes over the
timer's 2.4 GHz LoRa radio, so the timer can stand at the gate without a
network cable. It serves a web page with a practice and a race view on its
own Wi-Fi, and the same page on a computer through USB.

**State:** the firmware runs on the hardware below and the link logic is
tested on a PC. The radio link has not yet carried passes over the air: the
first test had the timer's antenna inside a metal enclosure.

## Hardware

| Part | What |
|---|---|
| ESP32-S3 board, 4 MB flash | the base station (`station/`): Wi-Fi, web page, USB |
| BETAFPV 2.4 GHz Nano receiver (ESP8285, SX1280 with amplifier) | the LoRa modem (`modem/`), on the S3's GPIO4 (RX) and GPIO5 (TX), 420000 baud |

The modem uses the same LoRa settings as the timer (`firmware/src/sx1281.cpp`):
2440 MHz, SF7, 812.5 kHz, CR 4/5, 12 symbol preamble, explicit header, CRC
on. It transmits at -10 dBm out of the SX1280, the lowest step ExpressLRS
used on this receiver. The timer answers at -10 dBm into its front end, the
most its driver allows (`sx1281.h`).

## How the link works

The base station polls the timer five times a second; the timer transmits
only to answer a poll for its network id, so the two never talk at once.
Each answer carries the timer's race state and, by priority, the seat
settings that were asked for, up to two passes not yet confirmed, or its
status (clock, race start, seats on, the poll's signal level). The next poll
confirms the passes it got; lost answers are asked for again, and a pass is
never counted twice. Commands (race start and stop, seat settings) ride in
the polls with a sequence number and are carried out once; one the timer has
not confirmed within 5 s is given up and reported, as a late race start is
worse than none. After a seat change the base station reads the seats back;
the timer answers that only once its scan has applied the change.

The formats are in [`firmware/src/gate_link.h`](../firmware/src/gate_link.h)
(shared by both ends), the base station's side and its JSON API in
[`common/base_link.h`](common/base_link.h), and the UART frames to the modem
in [`common/modem_frame.h`](common/modem_frame.h).

There is no authentication yet: anyone who sends polls with the network id
can start races and change the timer's seats.

## Using it

- **Wi-Fi:** join `C5-Gate-XXXX` (password `c5laptimer`, only there to stop
  accidental joins) and open <http://192.168.4.1>.
- **A computer on USB:** `python3 host/gate_bridge.py` serves the page at
  <http://127.0.0.1:8080> (needs pyserial; `--port` if more than one USB
  serial port is present).

The page keeps pilot names, colours and lap rules in the browser; the seats
(on, frequency, trigger level) are the timer's own and are set over the link.
Lap times come from the timer's clock, not from when packets arrive.

## Building and flashing

```sh
bash test/run.sh                    # PC tests: link logic against the timer's code, UART frames
cd station && pio run               # ESP32-S3
cd modem && pio run                 # ESP8285
```

The S3 is flashed over its USB port as usual. The modem is flashed through
the base station:

```sh
python3 host/flash_modem.py --port /dev/cu.usbmodemXXXX modem/.pio/build/nano_rx/firmware.bin
```

This switches the base station to passthrough, sends the modem ExpressLRS's
bootloader command (the modem firmware obeys it too), writes the image with
esptool and restarts the base station. The first time, while the receiver
still runs ExpressLRS, the command must reach it in its first two minutes
after power-up (before ExpressLRS starts its Wi-Fi): power the base station
up and run the script at once.

### Putting ExpressLRS back

Before the first flash, save the receiver's whole flash (2 MB) with esptool
`read_flash` through the same passthrough, twice, and compare the two. The
dump holds the receiver's binding, so keep it private. To go back, give the
dump to `flash_modem.py` instead of the modem image: the receiver comes back
bound as it was.
