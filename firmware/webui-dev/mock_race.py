"""The timer's race session for the mock, the same rules as firmware/src/race_logic.h
and the JSON of firmware/src/race_json.h: rounds that everyone flies at once
under a format, a final first to a number of laps, and auto-start.

A round ends by itself: by laps (and every final) once each pilot in it has
flown them, or `mins` after the start; by time, `mins` after the start each
pilot's next pass finishes their lap, and the round ends once all have, or
GRACE_MS after the time. A pilot is in a round from their first counted pass.
With a holeshot that pass only starts their clock. A pass before the start,
or sooner than the minimum lap after the pilot's last counted one (or the
start), is not counted.
"""

ROUNDS = 32
GRACE_MS = 30000
MAX_DELAY_MS = 60000
RANKS = ("laps", "best", "best3c", "best3")


def default_format():
    return {"end_by": "laps", "laps": 3, "mins": 2, "holeshot": True, "auto": 0,
            "delay_min": 2, "delay_max": 5, "min_lap_ms": 3000, "rank": "laps"}


def valid(f):
    return (f["end_by"] in ("laps", "mins") and 1 <= f["laps"] <= 50 and 1 <= f["mins"] <= 30
            and (f["auto"] == 0 or 10 <= f["auto"] <= 900) and 0 <= f["delay_min"] <= f["delay_max"] <= 30
            and 0 <= f["min_lap_ms"] <= 60000 and f["rank"] in RANKS)


class Session:
    def __init__(self):
        self.format = default_format()
        self.state = "idle"   # idle, staged, running, finishing, waiting
        self.rounds = []
        self.next_n = 1
        self.seats = {}
        self.next_ms = 0
        self.last_end = 0
        self.id = 1   # a new number each clear(), a byte as on the timer

    def busy(self):
        return self.state in ("staged", "running", "finishing")

    def set_format(self, form):
        """cmd=format: what is left out stays. Returns an error text, or None."""
        if self.busy():
            return "not while a round is staged or runs"
        f = dict(self.format)
        try:
            for k in ("laps", "mins", "auto", "delay_min", "delay_max", "min_lap_ms"):
                if k in form:
                    f[k] = int(form[k])
            if "holeshot" in form:
                f["holeshot"] = int(form["holeshot"]) != 0
            for k in ("end_by", "rank"):
                if k in form:
                    f[k] = form[k]
        except ValueError:
            return "bad format value"
        if not valid(f):
            return "end_by laps|mins, laps 1-50, mins 1-30, auto 0 or 10-900, delay 0-30 (min <= max), min_lap_ms 0-60000, rank laps|best|best3c|best3"
        self.format = f
        if self.state == "waiting":
            if f["auto"]:
                self.next_ms = self.last_end + f["auto"] * 1000
            else:
                self.state = "idle"
        return None

    def delay_for(self, rnd):
        f = self.format
        span = (f["delay_max"] - f["delay_min"]) * 1000
        return f["delay_min"] * 1000 + (rnd % (span + 1) if span else 0)

    def start(self, now, delay, final=False, final_laps=0):
        if self.busy() or not 0 <= delay <= MAX_DELAY_MS or (final and not 1 <= final_laps <= 50):
            return False
        f = self.format
        self.rounds.append({"n": self.next_n, "final": final, "end_by": "laps" if final else f["end_by"],
                            "laps": final_laps if final else f["laps"], "mins": f["mins"], "holeshot": f["holeshot"],
                            "min_lap_ms": f["min_lap_ms"], "start": now + delay, "end_ms": None})
        self.next_n += 1
        self.rounds = self.rounds[-ROUNDS:]
        self.seats = {}
        self.state = "staged"
        return True

    def stop(self, now):
        if self.state == "staged":
            self.rounds.pop()
            self.next_n -= 1
        elif self.state in ("running", "finishing"):
            self._end(now)
        self.state = "idle"

    def clear(self):
        if self.busy():
            return False
        self.rounds, self.next_n, self.state = [], 1, "idle"
        self.id = (self.id + 1) & 0xFF
        return True

    def pass_(self, seat, ms):
        if self.state not in ("running", "finishing"):
            return
        r = self.rounds[-1]
        if ms < r["start"]:
            return
        s = self.seats.setdefault(seat, {"in": False, "done": False, "laps": 0, "last": 0})
        if s["done"]:
            return
        frm = s["last"] if s["in"] else r["start"]
        clock_only = not s["in"] and r["holeshot"]
        if not clock_only and ms - frm < r["min_lap_ms"]:
            return
        s["in"], s["last"] = True, ms
        if not clock_only:
            s["laps"] += 1
        if s["laps"] >= r["laps"] if r["end_by"] == "laps" else ms >= r["start"] + r["mins"] * 60000:
            s["done"] = True
        if self.seats and all(x["done"] for x in self.seats.values() if x["in"]):
            self._end(ms)

    def step(self, now, rnd, blocked):
        if self.state == "staged":
            if now >= self.rounds[-1]["start"]:
                self.state = "running"
        elif self.state in ("running", "finishing"):
            r = self.rounds[-1]
            time_up = r["start"] + r["mins"] * 60000
            if now < time_up:
                return
            if r["end_by"] == "mins" and self.state == "running":
                self.state = "finishing"
                return
            end = time_up + GRACE_MS if r["end_by"] == "mins" else time_up
            if now >= end:
                self._end(end)
        elif self.state == "waiting" and now >= self.next_ms:
            if blocked:
                self.state = "idle"
            else:
                self.start(now, self.delay_for(rnd))

    def _end(self, ms):
        r = self.rounds[-1]
        r["end_ms"] = ms or 1
        self.last_end = ms
        self.state = "waiting" if self.format["auto"] and not r["final"] else "idle"
        self.next_ms = ms + self.format["auto"] * 1000

    def timer_race(self):
        """timer.race: 1 staged, 2 running (finishing too), else 0."""
        return {"staged": 1, "running": 2, "finishing": 2}.get(self.state, 0)

    def json(self):
        return {"session": self.id, "state": self.state, "next": self.next_ms if self.state == "waiting" else None,
                "format": dict(self.format), "rounds": [dict(r) for r in self.rounds]}
