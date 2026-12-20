#!/usr/bin/env python3
"""Mock of the timer's web API, for working on src/webui.html without a board.

Serves the page and fakes /api/state (with a simulated practice session:
pilots lapping, live signal, passes found like the firmware does), /api/hw,
the settings POSTs and /update. Standard library only:

    python3 -I firmware/webui-dev/mock_server.py [--port 8080] [--no-hw]

Then open http://localhost:8080/. To test the page's offline handling:

    curl -X POST 'http://localhost:8080/mock/offline?s=10'

and a 5.8 GHz receiver fault (back with ?state=scanning):

    curl -X POST 'http://localhost:8080/mock/scan?state=RADIO%20FAULT'

The API shapes follow src/webui.cpp and src/eth.cpp; when those change,
change this file too.
"""
import argparse
import json
import math
import os
import random
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

PAGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "webui.html")
SEATS = 8
SCAN_MS = 20          # simulation step
MIN_LAP_MS = 3000
BOOT_S = 227          # the board has been up this long when the mock starts


class Pilot:
    def __init__(self, rng, lap_s, floor, peak):
        self.rng = rng
        self.lap_s = lap_s
        self.floor = floor
        self.peak = peak
        self.next_gate = rng.uniform(1, lap_s)

    def rssi(self, t):
        """Signal at board time t (s): a floor with noise and a bump at the gate."""
        if t > self.next_gate + 2:
            self.next_gate += self.lap_s * self.rng.uniform(0.85, 1.2)
            self.height = self.peak * self.rng.uniform(0.8, 1.1)
        d = t - self.next_gate
        bump = getattr(self, "height", self.peak) * math.exp(-(d / 0.35) ** 2)
        return int(max(0, min(4096, self.floor + bump + self.rng.gauss(0, 45))))


class Board:
    def __init__(self, seed, hw, no_client=False):
        self.rng = random.Random(seed)
        self.lock = threading.Lock()
        self.hw = hw
        self.no_client = no_client
        self.scan_state = "scanning"
        self.boot()

    def boot(self):
        self.t0 = time.monotonic() - BOOT_S
        self.sim_ms = 0
        self.offline_until = 0.0
        self.name = "001"
        self.drop = 256
        self.min_lap = MIN_LAP_MS
        freqs = [5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917]
        self.slots = [{"on": 0, "f": f, "b": 2, "c": i + 1, "t": 3200, "g": 59, "r": 0, "n": 0, "best": 0}
                      for i, f in enumerate(freqs)]
        self.pilots = {}
        for i, (lap, floor, peak) in {0: (12.5, 1850, 1900), 1: (13.8, 2050, 1700),
                                      3: (15.2, 1950, 1500), 6: (11.6, 2200, 1650)}.items():
            self.slots[i]["on"] = 1
            self.pilots[i] = Pilot(self.rng, lap, floor, peak)
        self.slots[3]["t"] = 3300
        self.crossing = [None] * SEATS   # (peak, peak_ms) while above the threshold
        self.last_pass = [0] * SEATS
        self.laps = []
        self.next_id = 1
        self.leds = {"brightness": 60, "idle": "#203040", "flashMs": 400, "beep": True,
                     "pilot": ["#ff3b30", "#34c759", "#0a84ff", "#ffcc00", "#af52de", "#ff9500", "#5ac8fa", "#f2f2f2"]}
        # Run the simulation a while, so the page starts with passes.
        self.advance(BOOT_S * 1000 - 90_000, quiet=True)

    def now_ms(self):
        return int((time.monotonic() - self.t0) * 1000)

    def advance(self, to_ms=None, quiet=False):
        to_ms = self.now_ms() if to_ms is None else to_ms
        if quiet:
            self.sim_ms = to_ms
            return
        while self.sim_ms < to_ms:
            self.sim_ms += SCAN_MS
            t = self.sim_ms / 1000
            for i, p in self.pilots.items():
                s = self.slots[i]
                r = p.rssi(t)
                if not s["on"]:
                    continue
                s["r"] = r
                c = self.crossing[i]
                if c is None:
                    if r >= s["t"]:
                        self.crossing[i] = (r, self.sim_ms)
                elif r > c[0]:
                    self.crossing[i] = (r, self.sim_ms)
                elif r < s["t"] - self.drop:
                    self.crossing[i] = None
                    self.pass_(i, c[1])

    def pass_(self, i, at):
        last = self.last_pass[i]
        if last and at - last < self.min_lap:
            return
        lap = at - last if last else 0
        self.last_pass[i] = at
        s = self.slots[i]
        s["n"] += 1
        if lap and (not s["best"] or lap < s["best"]):
            s["best"] = lap
        self.laps.append({"id": self.next_id, "s": i + 1, "at": at, "lap": lap})
        self.next_id += 1
        self.laps = self.laps[-64:]

    def offline(self):
        return time.monotonic() < self.offline_until

    def state(self):
        self.advance()
        now = self.now_ms()
        client = "none" if self.no_client else "192.168.1.50"
        return {
            "up": now // 1000, "now": now, "ready": True, "scan": self.scan_state, "scanning": self.scan_state == "scanning", "minLap": self.min_lap, "drop": self.drop, "name": self.name,
            "eth": f"Ethernet: 100 Mbit, address 192.168.1.244 ({self.name}.local), link lost 0 times",
            "laprf": f"LapRF TCP 5403: client {client}, 1 connections, 5120 bytes in, 88231 bytes out, 0 dropped "
                     "(0 output overflows); passings: 0 waiting, 0 resent, 0 expired; stack free 1180 B",
            "power": "Power: PoE 46.1 V; charger input 5200 mV (USB), system 2304 mV, battery 0 mV "
                     "(no battery fitted, or full), not charging 0 mA, faults 0x00",
            "gps": "GPS: no fix, 0 satellites used, 7 in view, UTC (no date) --:--:--; time pulses 0, "
                   "none (normal without a fix); last data 0.1 s ago",
            "slots": [dict(s) for s in self.slots],
            "laps": list(reversed(self.laps[-40:])),
            "leds": self.leds,
        }

    def hw_report(self):
        up = self.now_ms() // 1000
        return {
            "power": {"poe_mv": 46100 + self.rng.randint(-80, 80), "vbus_mv": 5200, "sys_mv": 2304, "bat_mv": None,
                      "bat_pct": None, "charge": "none", "source": "poe", "faults": 0, "low": False},
            "gps": {"fix": False, "sats": 0, "in_view": 7, "utc": None, "pps": 0, "pps_age_ms": None, "ppm": None,
                    "nmea_age_ms": self.rng.randint(20, 900)},
            "lora": {"present": True, "state": "rx", "freq_mhz": 2440, "noise_dbm": round(-105.5 + self.rng.uniform(-1, 1), 1),
                     "rx_packets": 0, "last_rssi_dbm": None, "gate_polls": 0, "tx_enabled": True, "error": None},
            "eth": {"speed": 100, "ip": "192.168.1.244", "name": self.name, "direct": False, "link_drops": 0},
            "sys": {"up_s": up, "heap": 28340 + self.rng.randint(-600, 600), "heap_min": 19664, "heap_dma_largest": 21504,
                    "fw": "1.2.3-laprf.eth.2", "built": "Dec 19 2026 20:11:55", "image": "9f3a61c0", "slot": "ota_1", "reset": "restart",
                    "scan_per_s": 1000},
        }


def colour(v):
    v = v[1:] if v.startswith("#") else v
    return len(v) == 6 and all(c in "0123456789abcdefABCDEF" for c in v)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    board: Board = None

    def log_message(self, fmt, *args):
        if not self.path.startswith("/api/state") and not self.path.startswith("/api/hw "):
            super().log_message(fmt, *args)

    def send(self, code, body, kind="application/json", extra=()):
        data = body if isinstance(body, bytes) else body.encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        for k, v in extra:
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)

    def ok(self, good=True, problem=""):
        if good:
            self.send(200, '{"ok":true}')
        else:
            self.send(400, json.dumps({"ok": False, "error": problem}))

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n) if n else b""

    def form(self):
        q = parse_qs(self.body().decode(errors="replace"), keep_blank_values=True)
        return {k: v[0] for k, v in q.items()}

    def stall(self):
        """Offline: no answer at all, as when the cable is out."""
        time.sleep(4)
        self.close_connection = True

    def do_GET(self):
        b = self.board
        path = urlparse(self.path).path
        if path == "/":
            with open(PAGE, "rb") as f:
                self.send(200, f.read(), "text/html; charset=utf-8")
        elif path == "/api/state":
            if b.offline():
                return self.stall()
            with b.lock:
                self.send(200, json.dumps(b.state()))
        elif path == "/api/hw":
            if b.offline():
                return self.stall()
            if not b.hw:
                return self.send(404, "Nothing matches the given URI", "text/plain")
            with b.lock:
                self.send(200, json.dumps(b.hw_report()))
        elif path in ("/status", "/log", "/update"):
            self.send(200, f"(mock) {path[1:]} page of the timer\n", "text/plain; charset=utf-8")
        else:
            self.send(404, "Nothing matches the given URI", "text/plain")

    def do_POST(self):
        b = self.board
        url = urlparse(self.path)
        path = url.path
        if path == "/update":
            return self.update()
        if path == "/mock/offline":
            secs = float(parse_qs(url.query).get("s", ["10"])[0])
            b.offline_until = time.monotonic() + secs
            return self.send(200, f"offline for {secs} s\n", "text/plain")
        if path == "/mock/scan":
            b.scan_state = parse_qs(url.query).get("state", ["scanning"])[0]
            return self.send(200, f"scan {b.scan_state}\n", "text/plain")
        if b.offline():
            return self.stall()
        with b.lock:
            if path == "/api/slot":
                f = self.form()
                try:
                    slot, on, mhz, t = (int(f[k]) for k in ("slot", "on", "f", "t"))
                except (KeyError, ValueError):
                    return self.ok(False, "need slot, on, f and t")
                g = int(f["g"]) if f.get("g", "").lstrip("-").isdigit() else -1
                if "g" in f and f["g"] != "" and not 0 <= g <= 89:
                    return self.ok(False, "gain must be 0-89")
                if not (1 <= slot <= SEATS and on in (0, 1) and 0 <= t <= 4096):
                    return self.ok(False, "value out of range")
                if on and not 5180 <= mhz <= 5917:
                    return self.ok(False, "frequency must be 5180-5917 MHz")
                s = b.slots[slot - 1]
                s.update(on=on, f=mhz, t=t, b=0, c=0)
                if g >= 0:
                    s["g"] = g
                if on and slot - 1 not in b.pilots:
                    b.pilots[slot - 1] = Pilot(b.rng, 14.0, 2000, 1600)
                if not on:
                    s["r"] = 0
                return self.ok()
            if path == "/api/save":
                return self.ok()
            if path == "/api/laps/clear":
                b.laps.clear()
                b.last_pass = [0] * SEATS
                for s in b.slots:
                    s["best"] = 0
                return self.ok()
            if path == "/api/passend":
                f = self.form()
                try:
                    drop = int(f["drop"])
                except (KeyError, ValueError):
                    return self.ok(False, "need drop")
                if not 16 <= drop <= 2048:
                    return self.ok(False, "value out of range")
                b.drop = drop
                return self.ok()
            if path == "/api/name":
                name = self.form().get("name", "")
                good = 1 <= len(name) <= 32 and all(c.isdigit() or "a" <= c <= "z" or c == "-" for c in name) \
                    and not name.startswith("-") and not name.endswith("-")
                if good:
                    b.name = name
                return self.ok(good, "use 1-32 letters, digits or -, not starting or ending with -")
            if path == "/api/leds":
                f = self.form()
                L = b.leds
                if f.get("brightness", "").isdigit() and 0 <= int(f["brightness"]) <= 100:
                    L["brightness"] = int(f["brightness"])
                if f.get("flashMs", "").isdigit() and 50 <= int(f["flashMs"]) <= 3000:
                    L["flashMs"] = int(f["flashMs"])
                if f.get("beep", "").isdigit():
                    L["beep"] = f["beep"] != "0"
                if colour(f.get("idle", "")):
                    L["idle"] = "#" + f["idle"].lstrip("#").lower()
                for i in range(SEATS):
                    v = f.get(f"p{i + 1}", "")
                    if colour(v):
                        L["pilot"][i] = "#" + v.lstrip("#").lower()
                return self.ok()
            if path == "/api/leds/test":
                return self.ok()
            if path == "/api/hw/test":
                if not b.hw:
                    return self.send(404, "Nothing matches the given URI", "text/plain")
                try:
                    what = json.loads(self.body() or b"{}").get("what")
                except ValueError:
                    what = None
                if what in ("buzzer", "leds"):
                    return self.send(200, '{"ok":true}')
                if what == "lora_tx":
                    time.sleep(0.6)
                    return self.send(200, '{"ok":true,"sent":5,"tx_done":5}')
                return self.send(400, "unknown test\n", "text/plain")
        self.send(404, "Nothing matches the given URI", "text/plain")

    def update(self):
        """Like eth.cpp: raw firmware.bin body, text reply, then a restart."""
        b = self.board
        total = int(self.headers.get("Content-Length") or 0)
        if total == 0:
            return self.send(400, "empty upload\n", "text/plain; charset=utf-8")
        got, first = 0, None
        while got < total:
            chunk = self.rfile.read(min(65536, total - got))
            if not chunk:
                return
            first = chunk[0] if first is None else first
            got += len(chunk)
            time.sleep(0.02)   # a board writes flash at about this pace
        if first != 0xE9:
            return self.send(400, "not an ESP32 app image (send firmware.bin)\n", "text/plain; charset=utf-8")
        self.send(200, "OK: c5-laptimer 1.2.4-mock (Dec 19 2026 21:00:00) written to ota_0, restarting. "
                       "It is kept only if it gets back on the network.\n", "text/plain; charset=utf-8")
        with b.lock:
            b.boot()
            b.t0 = time.monotonic()   # uptime starts again
            b.sim_ms = 0
            b.offline_until = time.monotonic() + 6


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--no-hw", action="store_true", help="answer 404 on /api/hw, like older firmware")
    ap.add_argument("--no-client", action="store_true", help="report no LiveTime client connected")
    ap.add_argument("--seed", type=int, default=5)
    args = ap.parse_args()
    Handler.board = Board(args.seed, not args.no_hw, args.no_client)
    server = ThreadingHTTPServer((args.host, args.port), Handler)
    server.daemon_threads = True
    print(f"mock timer on http://{args.host}:{args.port}/ (Ctrl-C stops it)")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
