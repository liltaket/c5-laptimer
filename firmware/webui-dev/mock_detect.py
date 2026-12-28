"""Pass detection settings and the fly-through for the mock, in the API of the firmware
(src/detect_json.h), so Settings > Detection can be built and checked without a board.
The firmware owns the real rules; this follows their outline.

All levels are LapRF wire units, 64 per dB. Each seat has a quiet level (`floor`) and,
once a few passes were seen, their usual top (`peak`). One `mode` for all seats:
- manual (the default): a pass starts at the hand-set trigger (the slot's t) and ends
  `drop` below it.
- auto: nothing to set. A seat's first pass is held back (`held`) until a second one,
  then both are handed over with the times they happened; `state` is "learning" so far.
  Then a pass counts when its top is at most UNDER below the usual one.
- tuned: as auto, but a fly-through (calibrate) tells the usual top at once, and is not
  reported as a pass. A pass may be `sens` below it; `adapt`: it follows the passes.
  {adapt, sens} is shared by all seats, or a seat uses its own (`own`); `linked` says
  no seat does.
`state` is "unsure" on the seats that /mock/detect?unsure= names, and those of &weak= have a
weak pass held back that may still count.

The fly-through is waited for up to FLY_MS, then `cal` is "failed". A signal that stays up
longer than FLY_LONG_MS (a drone held at the timer) is none.
"""
import bisect

DB = 64
FLY_MS = 180000
FLY_LONG_MS = 5000
WINDOW = 400              # readings kept per seat for the quiet level (8 s at 20 ms)
SENS = (64, 2560)
DROP = (16, 2048)
UNDER = 8 * DB
RISE = 12 * DB            # a hump over the quiet level
KEYS = ("adapt", "sens")
MODES = ("manual", "auto", "tuned")


def settings():
    return {"adapt": True, "sens": UNDER}


class Detect:
    def __init__(self, seats):
        self.mode, self.drop = "manual", 160
        self.unsure, self.weak = set(), set()    # /mock/detect?unsure= and &weak=
        self.shared = settings()
        self.fly_ms = FLY_MS   # /mock/detect?fly_ms=
        self.seats = [{"own": False, "set": settings(), "floor": None, "peak": None, "held": [],
                       "cal": "idle", "cal_at": None, "since": 0} for _ in range(seats)]
        self.recent, self.ordered = [[] for _ in range(seats)], [[] for _ in range(seats)]   # the same readings as they came, and by size

    def use(self, i):
        s = self.seats[i]
        return s["set"] if s["own"] else self.shared

    def enter(self, i, hand_t):
        """Manual: where a pass starts. Else the lowest top that counts, None while learning."""
        peak = self.seats[i]["peak"]
        if self.mode == "manual":
            return hand_t
        return None if peak is None else peak - (self.use(i)["sens"] if self.mode == "tuned" else UNDER)

    def span(self, i, hand_t):
        """The levels a pass starts and ends at in the mock, in every mode."""
        if self.mode == "manual":
            return hand_t, hand_t - self.drop
        e = max(self.enter(i, hand_t) or 0, (self.seats[i]["floor"] or 4096) + RISE)
        return e, e - 4 * DB

    def found(self, i, at, peak, long_ms):
        """A pass the seat's signal showed: the passes to report now, none while the first one is held back."""
        s = self.seats[i]
        if s["cal"] == "fly":
            if long_ms <= FLY_LONG_MS:
                s.update(peak=peak, held=[], cal="done", cal_at=at)
            return []
        if s["peak"] is not None:
            if self.mode != "tuned" or self.use(i)["adapt"]:
                s["peak"] += round((peak - s["peak"]) / 4)
            return [(at, peak)]
        s["held"].append((at, peak))
        if len(s["held"]) < 2:
            return [(at, peak)] if self.mode == "manual" else []
        out = s["held"][1:] if self.mode == "manual" else s["held"]
        s.update(peak=peak, held=[])
        return out

    def state(self, i, on):
        if not on or self.seats[i]["floor"] is None:
            return None
        return "unsure" if i in self.unsure else "learning" if self.mode != "manual" and self.seats[i]["peak"] is None else "ok"

    def sample(self, i, r, now_ms):
        """One reading of a seat that is on: the quiet level, and the end of the wait for a fly-through."""
        s, rec, low = self.seats[i], self.recent[i], self.ordered[i]
        rec.append(r)
        bisect.insort(low, r)
        if len(rec) > WINDOW:
            del low[bisect.bisect_left(low, rec.pop(0))]
        if len(rec) >= 50:   # the low tenth of the last few seconds
            low = low[len(low) // 10]
            s["floor"] = low if s["floor"] is None else round(0.95 * s["floor"] + 0.05 * low)
        if s["cal"] == "fly" and now_ms - s["since"] > self.fly_ms:
            s["cal"] = "failed"

    @staticmethod
    def settled(s):
        return "idle" if s["cal_at"] is None else "done"

    def calibrate(self, seats, step, now_ms):
        for i in seats:
            s = self.seats[i]
            if step == "fly":
                s.update(cal="fly", since=now_ms)
            elif s["cal"] in ("fly", "failed"):
                s["cal"] = self.settled(s)

    def set(self, f):
        """cmd=detect: what is left out stays. Returns an error text, or None."""
        try:
            vals = {k: int(f[k]) for k in ("linked", "seat", "own", "peak", "drop") + KEYS if k in f}
        except ValueError:
            return "numbers only"
        if not vals and "mode" not in f:
            return "nothing to change"
        if f.get("mode", "manual") not in MODES:
            return "mode is manual, auto or tuned"
        if not SENS[0] <= vals.get("sens", SENS[0]) <= SENS[1]:
            return "sens must be 64-2560"
        if not DROP[0] <= vals.get("drop", DROP[0]) <= DROP[1]:
            return "drop must be 16-2048"
        if not 0 <= vals.get("peak", 0) <= 4095:
            return "peak must be 0-4095"
        if "seat" not in vals and ("own" in vals or "peak" in vals):
            return "own and peak need a seat"
        if "seat" in vals and "drop" in vals:
            return "drop is for all seats"
        if f.get("mode", self.mode) != self.mode:   # every seat learns from the start
            self.mode = f["mode"]
            for s in self.seats:
                s.update(peak=None, held=[], cal=self.settled(s))
        self.drop = vals.get("drop", self.drop)
        target = self.shared
        if "seat" in vals:
            if not 0 <= vals["seat"] < len(self.seats):
                return "seat must be 0-7"
            s = self.seats[vals["seat"]]
            if vals.get("own") and not s["own"]:
                s["set"] = dict(self.shared)   # starts from the shared settings
            if "own" in vals:
                s["own"] = vals["own"] != 0
            if "peak" in vals:
                s["peak"] = vals["peak"] or None
                if vals["peak"] or s["cal"] != "fly":
                    s["cal"] = "done" if vals["peak"] else "idle"
            target = s["set"]
        elif vals.get("linked"):   # every seat back on the shared settings
            for s in self.seats:
                s["own"] = False
        for k in KEYS:
            if k in vals:
                target[k] = vals[k] != 0 if k == "adapt" else vals[k]
        return None

    def held_top(self, i, s):
        if self.mode == "manual": return None
        return (s["peak"] or 3000) - 640 if i in self.weak else s["held"][-1][1] if s["held"] else None

    def json(self, slots):
        return {"mode": self.mode, "linked": not any(s["own"] for s in self.seats), **self.shared, "drop": self.drop,
                "seats": [{"state": self.state(i, slots[i]["on"]), "held": 0 if self.mode == "manual" else len(s["held"]) + (i in self.weak), "own": s["own"], **s["set"],
                           "enter": self.enter(i, slots[i]["t"]), "exit": slots[i]["t"] - self.drop if self.mode == "manual" else None, "held_top": self.held_top(i, s),
                           "floor": s["floor"], "peak": s["peak"], "cal": s["cal"], "cal_at": s["cal_at"]}
                          for i, s in enumerate(self.seats)]}
