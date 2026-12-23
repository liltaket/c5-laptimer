# ExpressLRS 4 on the air: facts for a receiver that only listens

What a receiver must know to follow an ExpressLRS 4 transmitter at 2.4 GHz and
read its sticks. This is a specification of facts: numbers, layouts and rules,
in our own words. It holds no source code from ExpressLRS (GPL-3.0), and none
of its names or structure, so that our receiver can be written from this file
and the chip makers' data sheets alone. Checked against version 4.2.0-RC1; the
packets, the rate numbers and the hop order are the same in 4.0.0 and 4.1.0.

The files in `basestation/test/elrs_vectors/` are for made-up UIDs. Version
4.2.0-RC1 made the hop orders, every packet with its check, its coding and the
values read from it: where this text and they disagree, they are right. Which
slot holds what follows the last section below, and the pause before a change
is made up.

| File | What |
|---|---|
| `hop.txt` | three UIDs, each with its sync word, CRC start and the 240 channels |
| `sticks.txt` | 120 stick packets in both switch modes, with what a receiver gives |
| `lora500_*.txt`, `k1000_*.txt`, `f1000_wide.txt` | what a transmitter sends, slot by slot |
| `lora500_rate_change.txt`, `lora500_switch_change.txt` | the same, with a change announced: of the rate, where the file ends, and of the switch mode |

Bytes are numbered from 0 here except in the UID, whose six bytes are 1 to 6.
Bit 0 is the lowest. `XOR` is exclusive or.

## The UID

Six bytes made from the binding phrase. Only bytes 3 to 6 matter on the air.
Two numbers come from them:

- **Sync word**, 32 bits: byte 3, byte 4, byte 5, byte 6 XOR 4 (byte 3
  highest).
- **CRC start**, 16 bits: (byte 5 × 256 + byte 6) XOR 0x0400.

The 4 in both is the protocol version. Version 3 has a 3 there, puts its sync
channel at 41 and cannot be followed with these rules: its packets are heard
but never pass the check.

## Channels and hopping

80 channels: 2400.4 MHz + n × 1 MHz, n from 0 to 79. Channel 40 is the **sync
channel**.

The hop order has 240 places, three blocks of 80. It is built like this:

1. In each block, place k holds channel k, except that place 0 holds 40 and
   place 40 holds 0.
2. A generator starts with the sync word as its state. Each step:
   state = (214013 × state + 2531011) mod 2^31, and the step gives
   state div 65536.
3. For each place from 0 to 239 in order, except the first of each block: take
   one step's number r, and exchange this place with the place
   (first of this block) + 1 + (r mod 79).

So each block starts on the sync channel, and it occurs nowhere else.

Time is divided in **slots** of fixed length, one packet per slot. Two counters
run in the transmitter:

- the **slot counter**, 8 bits, up by one each slot, 255 is followed by 0;
- the **hop position**, 0 to 239, up by one (239 is followed by 0) after each
  slot where (slot counter + 1) is a multiple of the rate's *slots per hop*.

They are independent: any hop position can go with any slot counter.

## Rates

| | LoRa 500 Hz | K1000 | F1000 |
|---|---|---|---|
| Rate number in sync packets | 29 | 36 | 33 |
| Slot | 2000 µs | 1000 µs | 1000 µs |
| Slots per hop | 4 | 2 | 2 |
| Time on the air | 1507 µs | 690 µs | 389 µs |
| Bytes on the air | 8 | 14 (coded) | 8 |
| Transmitter chips | SX1280, LR1121, LR2021 | LR1121, LR2021 | SX1280, LR2021 |
| Our SX1280 can receive it | yes | no (300 kbit/s FSK) | yes |

A packet begins at the start of its slot, so its end, which a receiver sees, is
the time on the air later. The transmitter's clock is a crystal: allow some tens
of ppm between it and the receiver's.

### Radio settings, LoRa 500 Hz

SF5, 812.5 kHz, coding rate 4/6 with long interleaving, preamble 12 symbols,
implicit header, 8 bytes, no CRC in the radio, the chip's default ("private",
0x1424 in the SX1280) sync word. IQ inverted when UID byte 6 is odd, standard
when it is even. The radio reports every packet it hears, also other people's
and noise: only the packet's own check tells.

On the SX1280 leave the register for frequency error compensation (0x093C) at
its reset value. The data sheet's advice to write 1 to it costs packets with an
implicit header. The other register advice for SF5 (0x0925 = 0x1E) applies, and
so does high sensitivity (0x0891, the two highest bits set).

### Radio settings, K1000

2-FSK, 300 kbit/s, deviation 100 kHz, no pulse filter, receiver bandwidth
467 kHz (LR1121) or 476 kHz (LR2021), preamble 16 bits, sync word 16 bits: UID
byte 6, then byte 5. Fixed length 14 bytes, no CRC in the radio, whitening on,
of the SX126x and LR11xx kind with its usual start value 0x0100. The coded bytes
in the vectors are before the radio's whitening.

### Radio settings, F1000

FLRC, 650 kbit/s with 0.6 MHz bandwidth, coding rate 1/2, BT 1.0, preamble
32 bits, 32-bit sync word (the one above), fixed length 8 bytes, 3-byte CRC in
the radio with the CRC start above as its seed, whitening off. The SX1280 has an
erratum (data sheet 16.4) for sync words that start with 8C 38 or 63 0E: the
transmitter then exchanges those two bytes in the radio. The hop order still
uses the word as it was.

## The packet: 8 bytes

| Byte | Bits | What |
|---|---|---|
| 0 | 0–1 | type: 0 sticks, 1 data, 2 sync |
| 0 | 2–7 | the check's highest 6 bits |
| 1–6 | | content |
| 7 | | the check's lowest 8 bits |

**The check** is a 14-bit CRC, polynomial 0x2E57 (the x^14 term left out),
highest bit first, no reflection and no final XOR, over bytes 0 to 6 with byte
0's six check bits as zeros. It starts at the lowest 14 bits of (CRC start XOR
slot counter). For a sync packet the slot counter counts as 0 there.

So only a sync packet can be checked by a receiver that does not know the slot
counter, and a stick packet that passes confirms it.

### Sync packet (type 2)

| Byte | What |
|---|---|
| 1 | hop position of this slot |
| 2 | slot counter of this slot |
| 3 | rate number |
| 4 | bit 0 switch mode (0 wide, 1 hybrid); bits 1–3 telemetry ratio; bit 4 two antennas; bits 5–6 link mode; bit 7 second bit of the switch mode, for longer packets than these |
| 5 | UID byte 5 |
| 6 | UID byte 6. With *model match* on, its lowest 6 bits are mixed with the model's number: ignore them |

Telemetry ratio codes: 0 none, 1 = 1:128, 2 = 1:64, 3 = 1:32, 4 = 1:16,
5 = 1:8, 6 = 1:4, 7 = 1:2. The default is 1:128 for these rates.

A rate number other than the one the receiver runs says that the transmitter is
about to change to that rate.

### Stick packet (type 0)

Bytes 1 to 5 hold four numbers of 10 bits, channels 1 to 4: the 40 bits as one
little-endian number, channel 1 lowest. The value v (0 to 1023) means
172 + v × 1639 / 1023, rounded to the nearest whole number (172 to 1811; the
middle is 992).

Byte 6:

| Bits | What |
|---|---|
| 0–5 | one of the switches, see below |
| 6 | for telemetry: ignore it |
| 7 | channel 5, the arm switch: 0 = 191, 1 = 1792 |

Channel units: 191 is 1000 µs, 992 is 1500 µs and 1792 is 2000 µs of a servo
pulse. Divisions below drop the remainder.

**Wide** switches (mode 0): the packet's slot counter tells which one:
i = ((counter mod 8) + (bit 3 of the counter)) mod 8. For i from 0 to 6 it is
channel 6 + i with the value 191 + v × 1601 / 63, where v is the 6 bits. For
i = 7 it is the transmitter's power, no channel.

**Hybrid** switches (mode 1): bits 3–5 tell which one.

- 0 to 5: channel 6 to 11. Bits 0–2: 0 = 191, 5 = 1792, 1 to 4 =
  391 + 240 × v, 6 or 7 = 992.
- 6 or 7: channel 12, with bits 0–3 as v: 191 + v × 1601 / 15.

### Data packet (type 1)

For the receiver's settings and telemetry. A simulator receiver ignores it, but
it counts as a packet heard, and passes the same check as a stick packet.

## K1000's coding

The 8 bytes become 16 code words of 7 bits, one for each half byte, the lower
half of byte 0 first, then its upper half, then byte 1's lower half and so on.
The code words for 0 to 15:

`00 71 62 13 54 25 36 47 38 49 5A 2B 6C 1D 0E 7F`

Any two differ in at least three bits, so one wrong bit in a word can be put
right. The bits are then spread over 14 bytes: for i from 0 to 6, byte 2i holds
bit i of code words 0 to 7 (word 0 in bit 0), and byte 2i + 1 holds bit i of
code words 8 to 15 in the same way.

## What the transmitter sends when

*Slot of the hop* below is the slot counter mod slots per hop, from 0.

**Silent slots.** A slot whose counter is a multiple of the telemetry ratio's
number is silent: the transmitter listens there. A receiver that only listens
answers nothing, but the pilot's own receiver, if it has power, does: on the
same channel, with the same layout, check and slot counter. Its type 0 is link
statistics and its type 1 telemetry, never sticks. Its answer begins before the
slot does. By calculation it ends 0.1 to 0.2 ms before a stick packet of that
slot would at LoRa 500 Hz, and about when one would at K1000, so its time does
not tell it from one. **Nothing heard in a silent slot is the transmitter's.**

**Regular sync packets** take the place of stick packets, only on the sync
channel, which comes every 80 hops (640 ms at LoRa 500 Hz, 160 ms at K1000 and
F1000):

- While no receiver answers with telemetry, one is due whenever more than 3 ms
  have gone since the last sync packet, so there may be two in one visit at LoRa
  500 Hz, and there is one at K1000 and F1000.
- It waits for a certain slot of the hop, or the first later one that is not
  silent: slot 0 for two packets, then slot 1 for two, and so on up to the last
  slot of the hop, then slot 0 again.
- With telemetry from a receiver one is due about every 5 s only.
- If telemetry is set to stop when armed, that is not so, and there are none
  while armed, once the telemetry has ended.

**Extra sync packets** come in slot 1 or 2 of a hop **on any channel**:

- Three announce a change of the rate, the switch mode, the telemetry ratio or
  the model, before it happens. They name the new values, and are sent at the
  old rate.
- One follows a data packet (type 1) and raises the telemetry ratio to 1:2. If
  more data packets follow, the next sync packet of any kind keeps it there; the
  first one with none before it takes it back.

**After an announced change of the rate or the switch mode** the transmitter
stops for some milliseconds and starts again: slot counter and hop position 0,
so its first packet has counter 1. The stick packets between announcement and
change still have the old switch mode. **After any other change** it stops for
some milliseconds too, but goes on in step: both counters have run on. In both
cases up to ten sync packets then go in slots 1 and 2 of its visits to the sync
channel, besides the regular ones.

**When the handset gives no new data** for about a second (it is off, or its
link to the transmitter is broken) nothing is sent, sync packets included. For
about another second the slot counter goes on and the hop position stands still;
then both stand still. So when it sends again, which may be after a few
milliseconds or much later, the slot counter may still fit a receiver's clock
while the hop position does not. The two orders then meet on a channel now and
then all the same, for some differences often enough that packets keep passing
for ever. Only a sync packet tells the hop position.

A transmitter in Europe's listen-before-talk version may leave out a packet when
the channel is taken. The counters and the hops go on.

At other rates than those above there may be a different packet length, or the
same packet more than once: not covered here.
