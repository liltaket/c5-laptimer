# Study: firmware updates for the timer over the gate link

Can the base station update the timer's firmware over the 2.4 GHz LoRa link,
how fast, and is it worth it? Numbers come from the datasheet formulas, the
code's constants and builds of this branch; no radio test was run for it.

**Since built** on this branch, as section 6 sketches it with LoRa SF6 as
the fast mode: [`basestation/README.md`](../basestation/README.md), "Updating
the timer over the link". Tested on a PC only.

**Short answer:** possible, and safe enough with the rollback the timer already
has, but not at the link's current setting: SF10 at 406 kHz needs about an
hour for a full image. A short-range fast mode (FLRC 650 kb/s or LoRa SF6 at
1625 kHz, both ends a few metres to some tens of metres apart) brings a
compressed full image to about a minute and a delta to seconds, from any
computer on the base station's USB. Bluetooth and the base station's Wi-Fi
cannot reach the timer (no 2.4 GHz antenna); the timer's own 5 GHz Wi-Fi can,
and would be as fast as Ethernet, but is untested on this board (section 5).

## 1. Is it possible?

| Item | Fact |
|---|---|
| Partitions (`firmware/partitions.csv`) | two app slots of 1.875 MB (`ota_0`, `ota_1`) and `otadata`: the same flow as the Ethernet update |
| Image (`firmware.bin`, this branch) | 1 195 648 B, 61 % of a slot |
| zlib -9 / heatshrink (w13) / xz | 747 495 / 870 113 / 655 620 B (the web page inside is already gzipped) |
| Delta, one small commit (detools, heatshrink / lzma) | 34 832 / 18 519 B |
| Delta, a day of work, 20 commits | 126 968 / 92 435 B |
| Decompression on the timer | zlib: miniz is in the ESP32-C5 ROM (`esp32c5.rom.ld`), about 43 kB RAM while it runs; delta: Espressif's `esp_delta_ota` (detools, heatshrink), a few kB, reads the running slot and writes the other |
| Rollback | `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`, `boot_policy.h` |

**The modem.** The base station's modem is the BETAFPV Nano receiver's
hardware (ESP8285, SX1280 with PA and LNA) running our own firmware
(`basestation/modem`), not ExpressLRS. It moves packets and stores nothing, so
the image streams from the base station through it:

- Can: LoRa packets up to 255 B, FLRC (RadioLib's `beginFLRC`, same chip),
  any SF and bandwidth the timer can, a mode switch per command.
- Cannot today: more than 64 B per UART frame (`modem::kMaxData`; the length
  byte allows 255), so packets stop at 62 B (`sx::kMaxPayload`).
- Ceiling: the 420 000 baud UART carries about 37-40 kB/s of chunks. That is
  above every radio setting below except a hair under FLRC 1.3 Mb/s.
- Storage: the ESP32-S3 base station has a 1.4 MB data partition
  (`default.csv`), room for a compressed image or a delta; or the computer
  streams it over the USB network.

**The timer's side.** The SX1281 holds one received packet, so each must be
read before the next one ends. Through the scan's 1 ms lends every 10 ms the
LoRa task can wait up to about 10 ms (`lora.cpp`, top of file): during an
update the scan pauses (no race is allowed then anyway). The update slot is
erased before the transfer starts, so no flash erase stalls the receiver in
the middle of it.

## 2. How fast?

`firmware/tools/ota_airtime.py` computes it. Assumptions: our 6-byte packet
header plus 5 bytes per chunk (net, session, chunk index); an ack of 15 B with
a 32-chunk bitmap; 5 ms turn at the timer, the base's 10 ms poll gap, UART
time per frame. "1:1" is one chunk per poll and its reply, like today's link;
"window" is 32 chunks back to back, one ack, lost chunks sent again.
Sensitivity is the datasheet's (tables 6-1, 6-5), lower is better.

Check against the link: a poll comes out at 98.9 ms and a reply with five
passes at 225 ms, the README's "about 100 ms" and "about 200 ms".

1 % loss each way (10 % changes the window times by under 10 %):

| Setting | Sensitivity | Air per chunk | 1:1 | Window | Full image | zlib | Delta, a day | Delta, one commit |
|---|---|---|---|---|---|---|---|---|
| LoRa SF10 406 kHz, 62 B (today) | -122 dBm | 225 ms | 141 B/s | 219 B/s | 91 min | 57 min | 9.6 min | 2.6 min |
| LoRa SF10 406 kHz, 255 B | -122 | 717 ms | 281 | 335 | 60 min | 37 min | 6.3 min | 104 s |
| LoRa SF9 812 kHz, 255 B | -117 | 195 ms | 971 | 1 224 | 16 min | 10 min | 104 s | 28 s |
| LoRa SF7 812 kHz, 255 B | -112 | 62 ms | 2 558 | 3 781 | 5.3 min | 3.3 min | 34 s | 9 s |
| LoRa SF6 1625 kHz, 255 B | -103 | 18 ms | 5 459 | 12 351 | 97 s | 61 s | 10 s | 3 s |
| LoRa SF5 1625 kHz, 255 B | -99 | 11 ms | 6 740 | 19 777 | 60 s | 38 s | 6 s | 2 s |
| FLRC 1.3 Mb/s CR 3/4, 127 B | -100 | 1.1 ms | 5 181 | 31 537 | 38 s | 24 s | 4 s | 1 s |
| FLRC 650 kb/s CR 3/4, 127 B | -103 | 2.3 ms | 4 875 | 30 036 | 40 s | 25 s | 4 s | 1 s |
| FLRC 325 kb/s CR 3/4, 127 B | -106 | 4.6 ms | 4 361 | 18 727 | 64 s | 40 s | 7 s | 2 s |

The fast rows are upper bounds: there the timer's packet handling and the
UART set the pace, not the air. Expect half of it, about a minute for a
compressed full image.

**Range.** The link was measured with 12.7 dB above the SNR limit at SF10
406 kHz through two walls with both ends turned down (README). SF7 812 kHz has
10.5 dB less (it lost 17 % there); FLRC 650 kb/s about 19 dB less. So the fast
modes are for the base station near the timer, which is how an update would be
done anyway. Free space would allow far more (14 dBm e.i.r.p., 2 dBi, -103 dBm: about 119 dB of
path), but near the ground expect tens of metres, not kilometres.

## 3. Is it wise?

**Bricking.** Low risk, the Ethernet update's rules already cover most of it:
the new image goes to the other slot, the running one is untouched until the
whole image has passed its hash (and signature), and a new image runs on trial
and goes back by itself. Power lost mid-transfer leaves the old image running;
a transfer then starts over (resume across a restart is not worth it for one
minute; resume after a dropped link is, from the bitmap in RAM).

One gap: `bootpolicy::decide` confirms a new image only once it is **online on
Ethernet**. Updated at the track without a cable, it would always go back
after 3 minutes. A link update needs a second way to confirm: the base station
sees the new boot and version in a status and sends a confirm command, or the
policy counts "polled by the base station and timing" as online.

**Race and timing.** An update must never run during a race or while passes
may come: the timer refuses to start one unless the race is stopped and no
pass came for a while, and the base station offers it only then. During it
the scan pauses and the gate link carries nothing else; afterwards the timer
restarts (about 4 s). The power-save rest mode keeps the receiver on, so a
base station can still wake the timer for an update.

**Battery.** About a minute of receiving costs little, but refuse below about
40 % on battery, when the charger reports a fault, or when the timer is hot,
so it is not cut off halfway (the power guard turns off a low battery).

**Law.** PTSFS 2025:1, 3 kap. 186 § (2400-2483.5 MHz, unspecified use) sets
only 25 mW e.i.r.p.: no limit on time on the air and none on bandwidth, so the
modem sending almost all the time for a minute, and FLRC at 1.2 MHz wide at
2482 MHz (2481.4-2482.6 MHz), are both allowed. 188 § would cap a non-hopping
signal at 10 mW/MHz, but we do not use it. The power limits stay as they are:
the timer only sends short acks at -10 dBm (driver ceiling -4 dBm), the modem
stays inside -10..+1 dBm.

**Authentication.** The link has none today: anyone on the network id can
start a race. Over the air, an unsigned update would let anyone nearby put
their own firmware on the timer. So: sign every image. ESP-IDF does this
without hardware secure boot (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`,
verify on update, ECDSA P-256 or RSA, both supported on the C5):
`esp_ota_end` refuses an image without a good signature. The private key stays
on the build computer; the base station only relays bytes and holds no secret.
The same check then protects `POST /update` on Ethernet, which is open to the
whole LAN today. The update commands themselves stay unauthenticated, so a
stranger could at most start or break off an update, not install one.

## 4. Alternatives

| Way | Time for a full image | Needs | Note |
|---|---|---|---|
| Ethernet, `POST /update` | about 12 s | a cable to the timer | exists; best at home and on PoE |
| USB to the timer | under a minute | a computer at the timer, PoE unplugged | first flash only; partition table, bootloader |
| The base station's USB network | as the link | a computer on the base station | the way an image reaches the base station for a link update |
| Link, today's SF10 | 1 hour; delta 2-10 min | nothing new on the radio | deltas only, and the timer sits idle meanwhile |
| Link, fast mode | about 1 min; delta seconds | the base station near the timer | the useful one |
| Hybrid: settings over the link, firmware by cable | - | exists (seat, charge commands) | covers most changes made at a track |

## 5. Other wireless paths

The timer's ESP32-C5 has Wi-Fi 6 on 2.4 and 5 GHz and Bluetooth LE, but the
board wires only the 5 GHz port (`ANT_5G`, the 5.8 GHz timing antenna); the
2.4 GHz port is not connected (`docs/PINMAP.md`).

| Path | Possible? | Full image | Notes |
|---|---|---|---|
| Bluetooth LE | no | - | 2.4 GHz only, no antenna on the timer |
| The base station's Wi-Fi (S3) | no | - | the S3 has 2.4 GHz only, the timer cannot hear it |
| The timer's own 5 GHz Wi-Fi access point | yes, untested | about 10-15 s, like Ethernet (the flash write sets the pace) | through the timing antenna; see below |
| LoRa fast mode via the base station | yes | about 1 min compressed, deltas seconds | sections 2-3 |

**5 GHz access point on the timer.** The timer restarts into an update mode
(like safe mode: no scan, no LoRa, plenty of RAM), opens an access point, and
the existing `/update` page takes the image. The base station can ask for it
over the link. Channels: 36-48 (5180-5240 MHz) are allowed outdoors at up to
200 mW but 10 mW/MHz (PTSFS 2025:1, 199 §), every 5 GHz computer and phone
has them, and they are off the FPV video band. 149-165 (204 §, 25 mW) match the
timing antenna better but many EU-configured clients do not use them, and
they are inside the FPV band. Open questions only a test answers: whether the
board's 5 GHz path transmits cleanly at 5.2 GHz through an antenna tuned for
5.8 GHz, and the range. The cost to the user: the computer or phone leaves its
own network while it uploads.

## 6. A design, if it is done

**Messages,** in the existing header (`lora_packet.h`), new types and poll
commands; the timer still only answers:

- `kCmdOtaBegin` (poll command): session, size (4), SHA-256 (32), format
  (raw, zlib, delta and the SHA-256 of the image it applies to), the fast
  mode. The timer checks the conditions above, erases the slot, and answers
  with a status carrying the update state.
- Both ends switch to the fast mode. Either end that hears nothing for 2 s
  goes back to SF10 406 kHz and the normal poll: the link can never be lost to
  a mode switch.
- `kTypeOtaData` (base -> timer): net, session, chunk index (2), up to 244 B
  (LoRa) or 116 B (FLRC). 32 of them back to back.
- `kTypeOtaAck` (timer -> base): net, session, first chunk (2), 32-bit bitmap,
  state. The base sends the missing ones with the next window.
- `kCmdOtaCommit`: the timer checks the hash and signature, sets the boot slot
  and restarts; `kCmdOtaAbort` drops it.
- `kCmdOtaConfirm` after the restart, once the status shows the new version;
  the boot policy takes it as online.
- The status carries the running image's SHA-256 prefix, so the base station
  knows which delta applies.

**Work, roughly:**

| Part | Days |
|---|---|
| Messages, timer receiver (esp_ota, window, bitmap), base sender, PC tests | 3 |
| Boot policy: confirm over the link | 0.5 |
| Modem: 255 B frames, fast mode with the fall-back (one modem flash) | 1.5 |
| Timer driver: FLRC or SF6 at 1625 kHz in `sx1281.cpp`, keeping its transmit limits | 1 |
| Base station: upload page or API, storage | 1 |
| Signed images (benefits Ethernet too) | 1 |
| Delta updates (`esp_delta_ota`, the timer's version in the status) | 1.5 |
| Radio test: range and loss of the fast mode at a track | 1 |

About two weeks in all; a first version without deltas and with LoRa SF6 (no
new modulation in the drivers) about one week.
