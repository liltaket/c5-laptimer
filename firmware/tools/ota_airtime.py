#!/usr/bin/env python3
"""Time to send a firmware image to the timer over the gate link, per radio
setting (docs/lora-ota-study.md).

LoRa time on air: firmware/src/lora_air.cpp, ported (datasheet 7.4.4).
FLRC: SX1280/SX1281 datasheet rev 3.2, 7.3.4, variable length, 4-byte AGC
preamble, 32-bit sync word, 2-byte CRC. Sensitivities: tables 6-1 and 6-5.

    python3 ota_airtime.py [bytes ...]    # image sizes; default: the study's
"""
import math
import sys


def lora_us(sf, bw, n, preamble=12):
    bits = 8 * n + 16 - 4 * sf + (8 if sf >= 7 else 0) + 20
    per = 4 * (sf - 2 if sf >= 11 else sf)
    payload = math.ceil(bits / per) * 5 if bits > 0 else 0
    symbols = preamble + (6.25 if sf <= 6 else 4.25) + 8 + payload
    return symbols * (1 << sf) * 1e6 / bw


def flrc_us(rb, cr, n):
    uncoded = 32 + 21 + 32
    tail = 6 if cr < 1 else 0
    coded = math.ceil((16 + 8 * n + 16 + tail) / cr)
    return (uncoded + coded) * 1e6 / rb


HEADER = 6                     # lora_packet.h
CHUNK_HEADER = 5               # net (2), session (1), chunk index (2)
ACK = HEADER + 2 + 1 + 2 + 4   # net, session, first chunk, 32-chunk bitmap
WINDOW = 32
TURN_MS = 5.0                  # the timer's turn from a packet heard to its reply on the air
GAP_MS = 10.0                  # base_link.h kPollGapMs
TX_SETUP_MS = 1.0


def uart_ms(n):
    return (n + 4) * 10 / 420.0   # modem_frame.h: 4 bytes of framing, 420000 baud


def modes():
    lora = [(10, 406250, -122, (62, 255)), (9, 812500, -117, (255,)), (7, 812500, -112, (255,)),
            (6, 1625000, -103, (255,)), (5, 1625000, -99, (255,))]
    for sf, bw, sens, payloads in lora:
        for pl in payloads:
            yield f"LoRa SF{sf} {bw // 1000} kHz, {pl} B", (lambda n, sf=sf, bw=bw: lora_us(sf, bw, n)), pl, sens
    for rb, sens in [(1300000, -100), (650000, -103), (325000, -106)]:
        yield f"FLRC {rb // 1000} kb/s CR 3/4, 127 B", (lambda n, rb=rb: flrc_us(rb, 0.75, n)), 127, sens


def throughput(air, pl, loss):
    """Bytes per second: stop-and-wait (a chunk per poll, the reply acks it)
    and a window of WINDOW chunks back to back with one ack."""
    data = pl - HEADER - CHUNK_HEADER
    t_data, t_ack = air(pl) / 1000, air(ACK) / 1000
    exchange = uart_ms(pl) + TX_SETUP_MS + t_data + TURN_MS + TX_SETUP_MS + t_ack + uart_ms(ACK) + GAP_MS
    stop_wait = data / exchange * (1 - loss) ** 2
    per_chunk = max(t_data + TX_SETUP_MS, uart_ms(pl))   # the UART overlaps the air
    window = WINDOW * per_chunk + TURN_MS + TX_SETUP_MS + t_ack + uart_ms(ACK) + GAP_MS
    windowed = WINDOW * data / window * (1 - loss) * (1 - loss / WINDOW)
    return data, t_data, t_ack, stop_wait * 1000, windowed * 1000


def main():
    sizes = [int(a) for a in sys.argv[1:]] or [1195648, 747495, 126968, 34832]
    print(f"{'setting':32} {'dBm':>5} {'data':>5} {'air ms':>7} {'ack ms':>7} {'1:1 B/s':>8} {'window B/s':>10}  "
          + "  ".join(f"{s:>9}" for s in sizes))
    for loss in (0.01, 0.10):
        print(f"-- {loss:.0%} of packets lost each way")
        for name, air, pl, sens in modes():
            data, td, ta, sw, wn = throughput(air, pl, loss)
            times = [(f"{s / wn / 60:7.1f} m" if s / wn >= 120 else f"{s / wn:7.0f} s") for s in sizes]
            print(f"{name:32} {sens:>5} {data:>5} {td:7.1f} {ta:7.1f} {sw:8.0f} {wn:10.0f}  " + "  ".join(times))


if __name__ == "__main__":
    main()
