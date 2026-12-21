#!/usr/bin/env python3
"""Records a timer's signal while drones fly, for test/pass_replay.cpp to try
pass detection settings on afterwards. For development only: nothing on the
timer or its page needs it.

    python3 tools/rssi_record.py 192.168.4.1 laps.txt

Reads the timer's LapRF signal stream over TCP, so it works on released
firmware too and changes no settings. The timer takes one LapRF client at a
time: this refuses to push out a connected LiveTime unless told to
(--replace).

While it records, a line typed in ends with Enter and is stored as a note:
    floor         every drone is off: replay calibrates the noise floor here
    fly           one fly-through each comes next: replay learns the peaks
    10 fast laps  ten passes on every seat come next
    1=10 2=8 race ten passes on seat 1 and eight on seat 2 come next
    0 outside     no pass comes next
Ctrl-C ends the recording.

The file is one item a line, times in microseconds of this computer's clock:
    seat <seat> <MHz> <LapRF threshold>
    rssi <time> <seat> <min> <max> <mean> <readings>   about every 20 ms
    pass <time> <seat> <timer's time> <peak>           found by the timer
    note <time> <text>
    gap <time>                                         the connection was lost
    state <time> <the timer's /api/state>
"""
import argparse
import json
import select
import signal
import socket
import struct
import sys
import time
import urllib.request

HEADER = "# c5-laptimer signal 1"
START, END, ESCAPE = 0x5A, 0x5B, 0x5C
TYPE_RSSI, TYPE_PASSING = 0xDA01, 0xDA09
INTERVAL_MS = 20        # the shortest the timer gives
KEEP_AWAKE_S = 10       # a LapRF message this often keeps an idle timer scanning
SILENT_S = 3            # no signal for this long: the connection is dead
WIRE_PER_DB = 64


def crc16(data):
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def encode(kind, payload=b""):
    size = 8 + len(payload)
    body = bytes([START]) + struct.pack("<HHH", size, 0, kind) + payload + bytes([END])
    body = body[:3] + struct.pack("<H", crc16(body)) + body[5:]
    out = bytearray([START])
    for byte in body[1:-1]:
        out += bytes([ESCAPE, byte + 0x40]) if byte in (START, END, ESCAPE, 0x11, 0x13) else bytes([byte])
    out.append(END)
    return bytes(out)


def stream_request(on):
    return encode(TYPE_RSSI, struct.pack("<BBBBBI", 0x24, 1, int(on), 0x25, 4, INTERVAL_MS))


class Decoder:
    """LapRF bytes to (type, [(tag, value bytes)]). bad: frames that did not check."""

    def __init__(self):
        self.frame = None
        self.escaped = False
        self.bad = 0

    def feed(self, data):
        for byte in data:
            if byte == START:
                if self.frame is not None:
                    self.bad += 1
                self.frame, self.escaped = bytearray([START]), False
            elif self.frame is None:
                continue
            elif byte == ESCAPE:
                self.escaped = True
            elif byte == END:
                frame, self.frame = bytes(self.frame) + bytes([END]), None
                record = self.parse(frame)
                if record:
                    yield record
                else:
                    self.bad += 1
            else:
                self.frame.append((byte - 0x40) & 0xFF if self.escaped else byte)
                self.escaped = False

    @staticmethod
    def parse(frame):
        if len(frame) < 8:
            return None
        size, crc, kind = struct.unpack_from("<HHH", frame, 1)
        if size != len(frame) or crc16(frame[:3] + b"\0\0" + frame[5:]) != crc:
            return None
        fields, at = [], 7
        while at < len(frame) - 1:
            if at + 2 > len(frame) - 1 or at + 2 + frame[at + 1] > len(frame) - 1:
                return None
            fields.append((frame[at], frame[at + 2:at + 2 + frame[at + 1]]))
            at += 2 + frame[at + 1]
        return kind, fields


class Recording:
    """The file, and what the last report needs. Times are given by the caller."""

    def __init__(self, out):
        self.out = out
        self.decoder = Decoder()
        self.streaming = None    # the timer's last answer to stream_request
        self.last_rssi_us = None
        self.passes = {}
        self.since = {}          # seat: [readings, highest] since the last report
        self.since_us = None
        self.readings = {}       # seat: all readings
        self.connected_us = 0    # time covered by them
        self.line(HEADER)

    def line(self, text):
        self.out.write(text + "\n")

    def state(self, state, now_us):
        self.line(f"state {now_us} {json.dumps(state, separators=(',', ':'))}")

    def seats(self, state):
        for i, seat in enumerate(state["slots"]):
            if seat["on"]:
                self.line(f"seat {i + 1} {seat['mhz']} {seat['t']}")

    def note(self, text, now_us):
        self.line(f"note {now_us} {text}")

    def gap(self, now_us):
        self.decoder.frame = None
        self.last_rssi_us = None
        self.line(f"gap {now_us}")

    def feed(self, data, now_us):
        """Stores what the timer sent; returns the passes in it as (seat, peak)."""
        found = []
        for kind, fields in self.decoder.feed(data):
            value = dict(fields)
            if kind == TYPE_RSSI and 0x24 in value:
                self.streaming = value[0x24][0] != 0
            elif kind == TYPE_RSSI and 1 in value:
                seat = value[1][0]
                low, high, mean = (struct.unpack("<f", value[tag])[0] for tag in (0x20, 0x21, 0x22))
                count = struct.unpack("<I", value[0x23])[0]
                self.line(f"rssi {now_us} {seat} {low:.0f} {high:.0f} {mean:.1f} {count}")
                if self.last_rssi_us is not None:
                    self.connected_us += now_us - self.last_rssi_us
                self.last_rssi_us = now_us
                self.readings[seat] = self.readings.get(seat, 0) + count
                recent = self.since.setdefault(seat, [0, 0])
                recent[0] += count
                recent[1] = max(recent[1], high)
            elif kind == TYPE_PASSING:
                seat = value[1][0]
                timer_us = struct.unpack("<Q", value[2])[0]
                peak = struct.unpack("<H", value[0x22])[0]
                self.line(f"pass {now_us} {seat} {timer_us} {peak}")
                self.passes[seat] = self.passes.get(seat, 0) + 1
                found.append((seat, peak))
        return found

    def report(self, now_us):
        """One line on each seat since the last report."""
        seconds = (now_us - self.since_us) / 1e6 if self.since_us else 0
        self.since_us = now_us
        parts = [f"seat {seat}: {high / WIRE_PER_DB:4.1f} dB, "
                 + (f"{count / seconds:.0f} readings/s, " if seconds else "") + f"{self.passes.get(seat, 0)} passes"
                 for seat, (count, high) in sorted(self.since.items())]
        self.since = {}
        return " | ".join(parts) or "no signal from the timer"


def now():
    return time.monotonic_ns() // 1000


def fetch_state(host):
    with urllib.request.urlopen(f"http://{host}/api/state", timeout=5) as answer:
        return json.load(answer)


def connect(host, port):
    link = socket.create_connection((host, port), timeout=5)
    link.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    link.sendall(stream_request(True))
    return link


def stop_stream(link, recording):
    """Turns the stream off again; False if the timer did not confirm it."""
    link.sendall(stream_request(False))
    end = time.monotonic() + 2
    while time.monotonic() < end:
        if select.select([link], [], [], 0.1)[0]:
            data = link.recv(4096)
            if not data:
                return False
            recording.feed(data, now())
            if recording.streaming is False:
                return True
    return False


def record(host, port, recording, notes, report_s=5):
    """Until KeyboardInterrupt. notes: a file to read notes from, or None.
    Returns whether the stream was turned off again."""
    link = None
    lost = False
    keep_awake = report = heard = time.monotonic()
    try:
        while True:
            if link is None:
                try:
                    link = connect(host, port)
                except OSError as error:
                    print(f"no connection to the timer ({error}), trying again", file=sys.stderr, flush=True)
                    time.sleep(1)
                    continue
                if lost:
                    print("connected again", file=sys.stderr, flush=True)
                heard = time.monotonic()
            why = None
            try:
                ready = select.select([link] + ([notes] if notes else []), [], [], 0.5)[0]
                if link in ready:
                    data = link.recv(4096)
                    if not data:
                        why = "the timer closed the connection (another LapRF client?)"
                    before = recording.last_rssi_us
                    for seat, peak in recording.feed(data, now()):
                        print(f"  pass on seat {seat}, peak {peak / WIRE_PER_DB:.1f} dB", flush=True)
                    if recording.last_rssi_us != before:
                        heard = time.monotonic()
                if time.monotonic() - keep_awake > KEEP_AWAKE_S:
                    keep_awake = time.monotonic()
                    link.sendall(encode(TYPE_RSSI))
            except OSError as error:
                why = str(error)
                ready = []
            if notes in ready and notes:
                text = notes.readline()
                if not text:
                    notes = None
                elif text.strip():
                    recording.note(text.strip(), now())
                    print(f"  noted: {text.strip()}", flush=True)
            if not why and time.monotonic() - heard > SILENT_S:
                why = f"no signal for {SILENT_S} s"
            if why:
                print(f"CONNECTION LOST: {why}", file=sys.stderr, flush=True)
                recording.gap(now())
                link.close()
                link, lost = None, True
                time.sleep(1)
                continue
            if time.monotonic() - report > report_s:
                report = time.monotonic()
                print(recording.report(now()), flush=True)
    except KeyboardInterrupt:
        pass
    if link is None:
        return False
    try:
        return stop_stream(link, recording)
    except OSError:
        return False
    finally:
        link.close()


def main():
    parser = argparse.ArgumentParser(description="Record a timer's signal for pass_replay.")
    parser.add_argument("host", help="the timer's address")
    parser.add_argument("file", help="the recording to write (must not exist)")
    parser.add_argument("--port", type=int, default=5403, help="LapRF port")
    parser.add_argument("--replace", action="store_true", help="push out a connected LapRF client (LiveTime)")
    args = parser.parse_args()

    state = fetch_state(args.host)
    if state.get("via") != "timer":
        sys.exit("that is not the timer itself (a base station has no signal stream)")
    if not state.get("slots") or not any(seat["on"] for seat in state["slots"]):
        sys.exit("the timer has no seat turned on")
    if state["laprf"]["client"] and not args.replace:
        sys.exit("a LapRF client (LiveTime) is connected; --replace pushes it out")

    # An end asked for by a script stops the stream too.
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    with open(args.file, "x", buffering=1) as out:
        recording = Recording(out)
        recording.state(state, now())
        recording.seats(state)
        print("recording; type a note and Enter, Ctrl-C ends it", flush=True)
        stopped = record(args.host, args.port, recording, sys.stdin)
        try:
            recording.state(fetch_state(args.host), now())
        except OSError as error:
            print(f"could not read the timer's state at the end: {error}", file=sys.stderr)
    seconds = recording.connected_us / 1e6
    for seat, count in sorted(recording.readings.items()):
        rate = f"{count / seconds:.0f} readings/s" if seconds else "no rate"
        print(f"seat {seat}: {rate}, {recording.passes.get(seat, 0)} passes found by the timer")
    if recording.decoder.bad:
        print(f"{recording.decoder.bad} damaged messages", file=sys.stderr)
    if not stopped:
        print("the timer did not confirm that its signal stream is off; it ends when the timer restarts",
              file=sys.stderr)
    if not recording.readings:
        sys.exit("nothing was recorded")


if __name__ == "__main__":
    main()
