"""The laps saved on the timer for the mock server: GET and POST /api/laps.

The answers are the firmware's own: laps_host.cpp runs the code that saves the
laps, copies them to the base station, answers and forgets them. What was flown,
each kind the same each time, ending some hours ago:
    days     laps and a race three days ago, a day without a date, a day with a
             loan and two race sessions, and this start's own morning
    part     as days, and the base station has not copied them all
    many     40 days: the base station has room for the newest ones only
    empty    nothing flown yet
    broken   they cannot be saved or read
    lent     the timer's own page while a friend uses it: 400, with a reason
    old      firmware that does not save them: 404
"""
import json
import subprocess
import threading
import time

import mock_host

SOURCES = ["firmware/webui-dev/laps_host.cpp"] + [f"basestation/common/{x}.cpp" for x in ("lap_copy", "base_link", "base_api", "turns")] + [
    f"firmware/src/{x}" for x in ("lap_store.cpp", "lap_saver.cpp", "lap_json.cpp", "mode_record.cpp", "mode_json.cpp", "wall_time.cpp", "form.cpp", "gate_link.cpp",
                                  "lora_packet.cpp", "lora_air.cpp", "ota_proto.cpp", "power_logic.cpp", "hw_json.cpp", "race_json.cpp", "channel_finder.cpp", "who_flies.cpp", "detect.cpp",
                                  "auto_finder.cpp", "pass_shape.cpp", "detect_json.cpp", "laprf_usb.cpp", "seal.cpp", "third_party/monocypher/monocypher.c",
                                  "third_party/monocypher/monocypher-ed25519.c")]
KINDS = ("days", "part", "many", "empty", "broken", "lent", "old")
LENT = "a friend uses it: what it has saved is its owner's"   # webui.cpp


def host():
    return mock_host.build(SOURCES)


class Laps:
    def __init__(self, kind="empty", dongle=True, boot=1):
        if kind not in KINDS:
            raise ValueError(f"no such kind: {kind}")
        self.kind, self.where, self.boot = kind, "dongle" if dongle else "timer", boot
        self.lock, self.run, self.last = threading.Lock(), None, 0.0

    def close(self):
        if self.run:
            self.run.stdin.close()
            self.run.wait()

    def answer(self, method, form):
        if self.kind == "lent":
            return 400, json.dumps({"ok": False, "error": LENT})
        with self.lock:
            now = time.monotonic()
            if not self.run:
                self.run, self.last = subprocess.Popen([host(), self.kind, self.where, str(int(1000 * time.time())), str(self.boot)],
                                                       stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True), now
            self.run.stdin.write(f"{int(1000 * (now - self.last))} {method} {form or '-'}\n")
            self.run.stdin.flush()
            self.last = now
            code, _, text = self.run.stdout.readline().partition(" ")
        return int(code), text
