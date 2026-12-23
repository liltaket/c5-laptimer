#!/usr/bin/env python3
"""Checks the base station's three USB parts at once while the simulator
mode is turned on and off, on the computer it is plugged into.

    python3 sim_soak.py --port /dev/cu.usbmodemXXXX --pilot p1 [--minutes 60] [--changes 200]
                        [--pause 0]

The network: the page again and again, each the same bytes as the first, and
/api/station and /api/sim between, as fast as they are answered or --pause
seconds apart: a run of each shows what the traffic does to the sticks' delay. The serial port: requests whose answers must be whole,
one of them always the same bytes. The controller: every report's length,
that it is at rest whenever the mode is off, and, with a handset on, how
long there was no report. For each change: from the press to the first
sticks, to the rest, and the longest time without an answer on the network.

The mode is off afterwards. Needs pyserial and hidapi (pip install hidapi);
the controller must be there already ("controller" in GET /api/sim), and no
race may run. Ends with 1 if anything was wrong.
"""
import argparse
import hashlib
import json
import struct
import sys
import threading
import time
import urllib.parse
import urllib.request

import hid
import serial

VID, PID = 0x303A, 0x4005
REPORT = struct.Struct("<8HB")
MIDDLE = 32788   # channel 992


def at_rest(report):
    axes = report[:8]
    return axes[2] == 0 and all(abs(axes[i] - MIDDLE) < 100 for i in (0, 1, 3)) and report[8] == 0


class Soak:
    def __init__(self, args):
        self.url, self.args = args.url, args
        self.stop = threading.Event()
        self.lock = threading.Lock()
        self.errors, self.count = [], {}
        self.answers = []    # when each network answer was complete
        self.reports = []    # (when, at rest)

    def wrong(self, text):
        with self.lock:
            self.errors.append("%.1f s: %s" % (time.monotonic() - self.began, text))
        print("WRONG", self.errors[-1], flush=True)

    def add(self, name, n=1):
        with self.lock:
            self.count[name] = self.count.get(name, 0) + n

    def get(self, path, form=None):
        data = urllib.parse.urlencode(form).encode() if form else None
        with urllib.request.urlopen(self.url + path, data, timeout=5) as r:
            return r.read()

    def network(self):
        first, i = None, 0
        while not self.stop.is_set():
            i += 1
            try:
                if i % 20 == 1:
                    page = self.get("/")
                    digest = hashlib.sha256(page).digest()
                    first = first or digest
                    if digest != first:
                        self.wrong("the page came with other bytes (%d)" % len(page))
                    self.add("network bytes", len(page))
                else:
                    body = self.get("/api/station" if i % 2 else "/api/sim")
                    json.loads(body)
                    self.add("network bytes", len(body))
                self.add("network answers")
                self.answers.append(time.monotonic())
            except (OSError, ValueError) as e:
                self.wrong("network: %s" % e)
            self.stop.wait(self.args.pause)

    def usb_serial(self):
        same = None
        with serial.Serial(self.args.port, 115200, timeout=2) as s:
            time.sleep(0.3)
            s.reset_input_buffer()
            i = 0
            while not self.stop.is_set():
                i += 1
                path = b"/api/none" if i % 2 else b"/api/station"
                s.write(b"GET " + path + b"\n")
                line = b"#"
                while line.startswith(b"#"):   # its log
                    line = s.readline()
                status, _, body = line.partition(b" ")
                if not line.endswith(b"\n"):
                    self.wrong("serial: no whole answer, %d bytes" % len(line))
                    continue
                if i % 2:
                    same = same or line
                    if line != same:
                        self.wrong("serial: another answer: %r" % line[:80])
                else:
                    try:
                        json.loads(body)
                    except ValueError:
                        self.wrong("serial: broken JSON: %r" % line[:80])
                self.add("serial answers")
                self.add("serial bytes", len(line))

    def controller(self):
        pad = hid.device()
        pad.open(VID, PID)
        while not self.stop.is_set():
            data = pad.read(64, 100)
            if not data:
                continue
            now = time.monotonic()
            if len(data) != REPORT.size:
                self.wrong("controller: a report of %d bytes" % len(data))
                continue
            self.reports.append((now, at_rest(REPORT.unpack(bytes(data)))))
        pad.close()

    def guarded(self, work):
        try:
            work()
        except Exception as e:   # one part that ends is a failure, not a quiet end
            self.wrong("%s ended: %s" % (work.__name__, e))

    def longest(self, times, begin, end):
        inside = [begin] + [t for t in times if begin < t < end] + [end]
        return max(b - a for a, b in zip(inside, inside[1:]))

    def change(self, on, rest_of_period):
        pressed = time.monotonic()
        self.get("/api/sim", {"on": 1, "pilot": self.args.pilot} if on else {"on": 0})
        answered = time.monotonic()
        self.stop.wait(rest_of_period)
        end = time.monotonic()
        reports = [r for r in self.reports if r[0] > pressed]
        row = {"answer_ms": 1000 * (answered - pressed), "network_gap_ms": 1000 * self.longest(self.answers, pressed, min(end, pressed + 2))}
        if on:
            sticks = [t for t, rest in reports if not rest]
            if sticks:
                row["first_sticks_ms"] = 1000 * (sticks[0] - pressed)
                row["report_gap_ms"] = 1000 * max([b - a for a, b in zip(sticks, sticks[1:])] or [0])
            view = json.loads(self.get("/api/sim"))
            row["state"], row["uart"] = view["state"], view["uart"]
            row["first_us"], row["delay_us"] = view["first_us"], view["delay_us"]
            total = view["delay_us"]["total"]
            if total:
                row["delay_mean_us"], row["delay_max_us"] = total["mean"], total["max"]
            if not view["on"]:
                self.wrong("the mode is not on")
        else:
            if [r for r in reports if r[0] > answered + 0.1 and not r[1]]:
                self.wrong("sticks after the mode was turned off")
            rest = [t for t, rest in reports if rest]
            if rest:
                row["rest_ms"] = 1000 * (rest[-1] - pressed)
            if self.reports and not self.reports[-1][1]:
                self.wrong("the controller is not at rest")
        return row

    def run(self):
        self.began = time.monotonic()
        view = json.loads(self.get("/api/sim"))
        if view["on"] or not view["controller"]:
            sys.exit("the mode must be off and the controller there: %s" % view)
        before = json.loads(self.get("/api/station"))["usb_repairs"]
        parts = [threading.Thread(target=self.guarded, args=(w,)) for w in (self.network, self.usb_serial, self.controller)]
        for t in parts:
            t.start()
        rows, period = [], self.args.minutes * 60 / self.args.changes
        self.stop.wait(3)
        usual = 1000 * self.longest(self.answers, self.answers[0], self.answers[-1])
        try:
            for i in range(self.args.changes):
                try:
                    row = self.change(i % 2 == 0, period)
                except (OSError, ValueError, KeyError) as e:
                    self.wrong("change %d: %s" % (i + 1, e))
                    continue
                rows.append((i % 2 == 0, row))
                print(i + 1, json.dumps(row), flush=True)
        finally:
            self.get("/api/sim", {"on": 0})
            self.stop.set()
            for t in parts:
                t.join()
        after = json.loads(self.get("/api/station"))["usb_repairs"]
        if after != before:
            self.wrong("USB was repaired: %s, before %s" % (after, before))
        print(json.dumps(dict(self.count, controller_reports=len(self.reports), usual_network_gap_ms=round(usual, 1))))
        for on, name in ((True, "on"), (False, "off")):
            for key in ("answer_ms", "network_gap_ms", "first_sticks_ms", "report_gap_ms", "delay_mean_us", "delay_max_us", "rest_ms"):
                v = sorted(r[key] for o, r in rows if o == on and key in r)
                if v:
                    print("%-4s%-16s n %4d  median %8.1f  largest %8.1f" % (name, key, len(v), v[len(v) // 2], v[-1]))
        print("%d wrong" % len(self.errors))
        return 1 if self.errors else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", required=True, help="the base station's USB serial port")
    ap.add_argument("--pilot", required=True, help="a pilot with a UID in /api/goggles")
    ap.add_argument("--url", default="http://192.168.7.1")
    ap.add_argument("--minutes", type=float, default=60)
    ap.add_argument("--changes", type=int, default=200)
    ap.add_argument("--pause", type=float, default=0, help="seconds between two requests over the network")
    sys.exit(Soak(ap.parse_args()).run())


if __name__ == "__main__":
    main()
