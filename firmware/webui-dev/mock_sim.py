"""The base station's /api/sim for the mock (basestation/common/sim_mode.h): the pilot's handset moves the
sticks of a game controller, and the timer is out of reach meanwhile. What the handset does is what
/mock/sim says."""
import math
import time

BUSY = "the base station is a simulator's game controller now and has no link to the timer: turn that off first"
TEXTS = {
    "no_receiver": "the receiver board does not answer", "no_radio": "the receiver board's radio does not answer it",
    "starting": "the receiver board starts its radio", "nothing": "no handset is heard",
    "unmatched": "something sends in this rate's rhythm, but nothing that fits", "following": "the handset is followed",
    "lost": "the handset was followed and is not heard any more",
    "other_rate": "the handset said that it changes to another packet rate"}
REST = [992, 992, 172, 992] + [172] * 8
RESTART_S, FIND_S = 3, 0.4


class Sim:
    def __init__(self):
        self.old = False          # firmware without it
        self.board = 7            # c5-gate-modem's version: 7 and later can follow a handset; 0: it has not said yet
        self.controller = False   # in the USB device: the first time takes a restart
        self.scene = "following"  # the state it comes to
        self.usb = True           # a computer has the controller
        self.lost_pct = 0.2
        self.on, self.pilot, self.since, self.back, self.into, self.refused, self.trouble = False, "", 0.0, 0.0, False, None, None
        self.came_back = 0        # restarts nobody asked for that it came back from
        self.asked = []

    def away(self):
        """The base station restarts: nobody answers."""
        now = time.monotonic()
        if self.back and now >= self.back:
            self.back, self.refused, self.since = 0.0, self.trouble, now
            self.on, self.trouble = self.into and not self.refused, None
        return bool(self.back) and now > self.back - RESTART_S

    def state(self):
        if self.scene in ("no_receiver", "no_radio"):
            return self.scene
        t = time.monotonic() - self.since
        if t < FIND_S:
            return "starting" if t < 0.1 else "nothing"
        return self.scene

    def channels(self):
        if self.state() != "following":
            return REST
        t = time.monotonic()
        roll = 0.55 * math.sin(1.9 * t) * math.sin(0.43 * t) + 0.12 * math.sin(5.1 * t)
        pitch = 0.35 + 0.4 * math.sin(1.3 * t + 1) * math.sin(0.31 * t)
        throttle = -0.25 + 0.45 * math.sin(1.1 * t + 2) + 0.12 * math.sin(3.7 * t)
        yaw = 0.5 * math.sin(1.9 * t - 0.4) * math.sin(0.43 * t)
        return [round(992 + 819 * max(-1, min(1, x))) for x in (roll, pitch, throttle, yaw)] + [1811, 172, 992] + [172] * 5

    def json(self):
        out = {"on": self.on, "controller": self.controller, "restarting": bool(self.back), "refused": self.refused,
               "receiver": {"firmware": f"c5-gate-modem {self.board}" if self.board else "", "can_follow": self.board >= 7}}
        if not self.on:
            return out
        state, n = self.state(), int(500 * (time.monotonic() - self.since))
        good, lost = state == "following", int(n * self.lost_pct / 100)
        spread = lambda mean: {"mean": mean, "p99": mean * 2, "max": mean * 4} if good else None
        return dict(out, pilot=self.pilot, rate="lora500", state=state, text=TEXTS[state], came_back=self.came_back, usb=self.usb, resting=not good,
                    channels=self.channels(), first_us=412000 if good else None, uart={"baud": 2000000, "broken": 0},
                    handset=None if state in ("no_receiver", "starting") else dict(
                        {"switches": "hybrid", "silent_every": 0, "ppm": 4, "other_rate": 6 if state == "other_rate" else None},
                        **({"other_rate_name": "lora250"} if state == "other_rate" else {})),
                    by_rate={"slot_us": 2000, "air_us": 1507, "expected": n, "received": n - lost, "lost": lost, "gaps": 0,
                             "longest_gap": 1, "longest_gap_us": 2000, "times_lost": 0, "syncs": 9, "failed": 0} if good else None,
                    packets=n, reports=n, replaced=0,
                    delay_us={"held": spread(60), "wire": spread(150), "to_usb": spread(70), "to_computer": spread(520), "total": spread(800)})

    def change(self, f, pilots, against):
        """A POST: (error text or None, whether it restarts)."""
        now = time.monotonic()
        self.asked.append(dict(f))
        if self.back:
            return "the base station is restarting", False
        if "reset" in f:
            return (None if self.on else "the simulator is not on"), False
        into = False
        if "controller" in f:
            if f["controller"] not in ("0", "1"):
                return "controller must be 1 or 0", False
            if (f["controller"] == "1") == self.controller:
                return None, False
            if against:
                return against, False
            keep = f["controller"] == "1"
        elif f.get("on") == "0":
            self.on = False
            return None, False
        elif f.get("on") == "1":
            if not pilots:
                return "no pilot has a UID yet: set one for the goggles first", False
            if f.get("pilot") not in pilots:
                return "this pilot has no UID: set it for the goggles first", False
            if f.get("rate", "lora500") != "lora500":
                return "the receiver board cannot receive this rate, only lora500", False
            if not self.on and (against or self.board < 7):
                return against or not self.board and "the receiver board has not said yet what it runs: try again in a few seconds" or "the receiver board's firmware is too old to follow a handset: flash it first", False
            self.pilot, self.refused, self.came_back = f["pilot"], None, 0
            if self.controller:
                self.on, self.since = True, now
                return None, False
            keep = into = True
        else:
            return "on must be 1 or 0", False
        self.on, self.controller, self.into, self.refused, self.back = False, keep, into, None, now + 0.3 + RESTART_S
        return None, True

    def mock(self, q):
        """/mock/sim?scene=<state>, controller=, usb=, board=, old=, trouble=<why it is refused after the restart>,
        crash=1: a restart nobody asked for, after which it goes on, or crash=4: once too often, and it does not."""
        if "scene" in q:
            if q["scene"] not in TEXTS:
                return "no such scene"
            self.scene = q["scene"]
        for key in ("controller", "usb", "old", "on"):
            if key in q:
                setattr(self, key, q[key] == "1")
        if q.get("on") == "0":
            self.into = False   # also once a restart under way is over
        self.board = int(q.get("board", self.board))
        self.lost_pct = float(q.get("lost", self.lost_pct))
        self.trouble = q.get("trouble", self.trouble)
        if "crash" in q and self.on:
            self.came_back += 1
            self.into, self.back = True, time.monotonic() + RESTART_S
            self.trouble = "the base station restarted by itself again and again while it was on" if q["crash"] == "4" else None
        return f"sim {self.scene}, controller {self.controller}"
