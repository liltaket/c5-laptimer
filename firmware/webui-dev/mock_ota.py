"""The base station's firmware update for the mock (mock_server.py --gate):
GET /api/ota, POST /api/ota action=start|cancel and POST /api/ota/package,
shaped like basestation/common/ota_update.cpp (Updater::api). An update runs
through the steps in about half a minute, faster than on the air.

    curl -X POST 'http://localhost:8081/mock/ota?fail=send'   # the next update stops while sending, and can go on for HOLD_S
    curl -X POST 'http://localhost:8081/mock/ota?link=0'      # no timer on the gate link
    curl -X POST 'http://localhost:8081/mock/ota?modem=0'     # a modem too old for updates
    curl -X POST 'http://localhost:8081/mock/ota?timer=<id>'  # the timer runs this build

With --published DIR the page reads the newest published firmware from DIR
(latest.json and packages/, as firmware/tools/ota_publish.py writes them)
instead of GitHub.
"""
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import ota_package  # noqa: E402

STEPS = ["check", "restart", "prepare", "fast", "send", "verify", "reboot", "confirm"]
SECONDS = {"check": 1.0, "restart": 3.0, "prepare": 1.0, "fast": 0.6, "verify": 1.5, "reboot": 3.0, "confirm": 6.0}
HOLD_S = 60    # the timer waits this long for a start again when the link failed it (fast or send)
RATE = 40000   # bytes a second while sending: faster than the air, to try the page


class Ota:
    def __init__(self):
        self.timer = {"id": "a31ed396d1626379", "version": "1.2.3-laprf.eth.2+c5lapt", "update_mode": False,
                      "on_trial": False, "protocol": 1, "state": "idle", "error": "none"}
        self.protocol = 1
        self.package = None   # {"version", "id", "bytes", "parts"}
        self.link = True
        self.modem_ok = True
        # After the base station's own update, seconds from when it answers again until its modem has named itself, the
        # timer is heard, the race is read, and the computer reaches GitHub (the base station is one of its network cards).
        self.back_at = float("-inf")
        self.back_s = {"modem": 1.5, "heard": 4.0, "race": 5.0, "github": 6.0}
        self.confirm_s = SECONDS["confirm"]
        self.fail_at = None
        self.step = "idle"
        self.error = None
        self.failed_at = None
        self.start = self.step_start = 0.0
        self.part = None
        self.log = []
        self.held = None      # (until, bytes): what the link failed can go on from there
        self.from_bytes = 0

    def load(self, data):
        try:
            parts = ota_package.parse(data)
        except ota_package.Error as e:
            return str(e)
        self.package = {
            "version": parts[0][5].decode(errors="replace"), "id": parts[0][3].hex(), "bytes": len(data),
            "parts": [{"kind": "full", "bytes": p[2]} if p[0] == ota_package.KIND_FULL else
                      {"kind": "delta", "from": p[4].hex(), "bytes": p[2]} for p in parts],
        }
        return None

    def say(self, text):
        self.log.append(f"{time.monotonic() - self.start:.1f} s {text}")

    def begin(self):
        if self.step not in ("idle", "done", "failed"):
            return "an update is running"
        if not self.package:
            return "no package loaded"
        if not self.link or not self.back("heard"):
            return "no link to the timer"
        if self.held:
            self.from_bytes, self.held, self.error, self.failed_at = self.held[1], None, None, None
            self.step, self.step_start = "prepare", time.monotonic()
            self.say(f"started again: going on from {self.from_bytes} bytes")
            return None
        if not self.modem_ok or not self.back("modem"):
            return "the base station's modem is too old for updates: flash it"
        self.start = self.step_start = time.monotonic()
        self.log, self.error, self.failed_at, self.from_bytes = [], None, None, 0
        self.before = dict(self.timer)
        self.part = next((p for p in self.package["parts"] if p.get("from") == self.timer["id"]),
                         self.package["parts"][0])
        self.step = "check"
        self.say(f"update of {self.package['version']}")
        return None

    def cancel(self):
        if self.held:
            self.held, self.timer["update_mode"] = None, False
        if self.step in ("idle", "done", "failed"):
            return
        self.fail("cancelled")

    def fail(self, why):
        done = self.sent() if self.step == "send" else self.from_bytes
        self.failed_at, self.step, self.error = self.step, "failed", why
        self.say(f"stopped: {why}")
        if self.failed_at in ("fast", "send") and why != "cancelled":
            self.held, self.from_bytes = (time.monotonic() + HOLD_S, done), done
        else:
            if self.timer["on_trial"]:   # it goes back to the image it had
                self.timer = dict(self.before)
            self.timer["update_mode"] = False

    def restarted(self, back_at):
        """The base station answers again at back_at: the update's state is gone, the package stays (it is in flash)."""
        self.step, self.error, self.failed_at, self.held, self.part, self.log = "idle", None, None, None, None, []
        self.back_at = back_at

    def back(self, what):
        return time.monotonic() >= self.back_at + self.back_s[what]

    def blocks(self):
        """The update has the radio, or waits to go on: no polls and no commands meanwhile. The new image is polled as usual."""
        return self.held is not None or self.step not in ("idle", "confirm", "done", "failed")

    def sent(self):
        return min(self.part["bytes"], self.from_bytes + int((time.monotonic() - self.step_start) * RATE))

    def advance(self):
        if self.held and time.monotonic() >= self.held[0]:
            self.held, self.timer["update_mode"] = None, False
        if self.step in ("idle", "done", "failed"):
            return
        now = time.monotonic()
        took = now - self.step_start
        need = (self.part["bytes"] - self.from_bytes) / RATE if self.step == "send" else self.confirm_s if self.step == "confirm" else SECONDS[self.step]
        if self.fail_at == self.step and took > need / 2:
            self.fail_at = None
            return self.fail({"send": "the fast link failed every time: move the base station closer"}.get(
                self.step, "the timer did not answer"))
        if took < need:
            return
        self.say({"check": "timer may update", "restart": "timer in update mode", "prepare": "timer ready: slot erased",
                  "fast": "fast link up", "send": f"all {self.part['bytes']} bytes sent",
                  "verify": "timer checked the new image: hash and image good",
                  "reboot": "timer runs the new image, on trial", "confirm": "new image kept: update done"}[self.step])
        if self.step == "restart":
            self.timer["update_mode"] = True
        if self.step == "reboot":
            self.timer.update(id=self.package["id"], version=self.package["version"][:24], update_mode=False,
                              on_trial=True)
        if self.step == "confirm":
            self.timer["on_trial"] = False
            self.step = "done"
            return
        self.step = STEPS[STEPS.index(self.step) + 1]
        self.step_start = now

    def state(self):
        self.advance()
        now = time.monotonic()
        at = self.failed_at if self.step == "failed" else self.step

        def mark(name):
            if self.step == "idle":
                return "pending"
            if self.step == "done":
                return "done"
            i, j = STEPS.index(name), STEPS.index(at)
            return "done" if i < j else ("failed" if self.step == "failed" else "active") if i == j else "pending"

        send = None
        if self.part:
            done = self.part["bytes"] if STEPS.index(at if at in STEPS else "confirm") > 4 or self.step == "done" else \
                self.sent() if self.step == "send" else self.from_bytes
            left = (self.part["bytes"] - done) / RATE if self.step == "send" else None
            pieces = (done + 239) // 240
            send = {"part": self.part["kind"], "bytes": done, "total": self.part["bytes"],
                    "rate": RATE if self.step == "send" else 0, "eta_s": round(left) + 1 if left is not None else None,
                    "sf": 6, "bw_khz": 1625, "pieces": pieces, "again": pieces // 30, "acks": pieces // 24,
                    "asks": 1, "fallbacks": 0, "heard": pieces, "bad_crc": 0, "lost": 0}
        return {
            "package": self.package,
            "timer": dict(self.timer) if self.link and self.back("heard") else None,
            "link": self.link and self.back("heard") and self.step not in ("restart", "reboot") and not self.held,
            "modem_ok": self.modem_ok and self.back("modem"),
            "protocol": self.protocol,
            "step": self.step,
            "active": self.step not in ("idle", "done", "failed"),
            "resumable": self.held is not None,
            "error": self.error,
            "steps": [{"name": n, "state": mark(n)} for n in STEPS],
            "elapsed_ms": 0 if self.step == "idle" else int((now - self.start) * 1000),
            "send": send,
            "log": self.log[-24:],
        }


def multipart_file(body, content_type):
    """The first file field's bytes of a multipart/form-data body."""
    boundary = content_type.split("boundary=", 1)[-1].strip().strip('"').encode()
    for part in body.split(b"--" + boundary):
        head, _, data = part.partition(b"\r\n\r\n")
        if b"filename=" in head:
            return data[:-2] if data.endswith(b"\r\n") else data
    return None
