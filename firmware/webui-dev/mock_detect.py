"""Pass detection settings and calibration for the mock, in the API the detection
firmware (branch `detection`) gives the page, so Settings > Detection can be built and
checked without a board. The firmware owns the real rules; this follows their outline.

All levels are LapRF wire units, 64 per dB. Each seat has a quiet level (`floor`) and
the peak of its passes (`peak`). Automatic: a pass starts `sens` below the peak (never
less than 6 dB above the floor) and ends `drop` below that (never less than 3 dB above
the floor). `adapt`: the peak follows the passes. Until a seat has a peak, and with
automatic off, its hand-set trigger (the slot's t) counts, as with older firmware.
A set of settings {auto, adapt, sens, drop} is shared by all seats, or a seat uses its
own (`own`); `linked` says no seat does.

Calibration: `floor` listens FLOOR_MS for the quiet level and fails with "signal" when a
reading is more than 6 dB over the mean (a video transmitter on); then `fly` waits up to FLY_MS for one pass and takes its peak.
"""

DB = 64
FLOOR_MS = 2000
FLY_MS = 60000
WINDOW = 400              # readings kept per seat for the quiet level (8 s at 20 ms)
SENS = (64, 2560)
DROP = (16, 2048)
KEYS = ("auto", "adapt", "sens", "drop")


def settings():
    return {"auto": True, "adapt": True, "sens": 10 * DB, "drop": 160}


class Detect:
    def __init__(self, seats):
        self.shared = settings()
        self.seats = [{"own": False, "set": settings(), "floor": None, "peak": None, "cal": "idle",
                       "cal_at": None, "cal_err": None, "since": 0, "lows": [], "high": 0} for _ in range(seats)]
        self.recent = [[] for _ in range(seats)]

    def use(self, i):
        s = self.seats[i]
        return s["set"] if s["own"] else self.shared

    def enter(self, i, hand_t):
        s, u = self.seats[i], self.use(i)
        if not u["auto"] or s["peak"] is None or s["floor"] is None:
            return hand_t
        return min(4096, max(s["floor"] + 6 * DB, s["peak"] - u["sens"]))

    def exit(self, i, hand_t):
        s, e = self.seats[i], self.enter(i, hand_t)
        return max((s["floor"] or 0) + 3 * DB, e - self.use(i)["drop"]) if s["floor"] is not None else e - self.use(i)["drop"]

    def sample(self, i, r, now_ms):
        """One reading of a seat that is on: the quiet level, and the calibration steps."""
        s, rec = self.seats[i], self.recent[i]
        rec.append(r)
        del rec[:-WINDOW]
        if len(rec) >= 50 and s["cal"] != "floor":   # the low tenth of the last few seconds
            low = sorted(rec)[len(rec) // 10]
            s["floor"] = low if s["floor"] is None else round(0.95 * s["floor"] + 0.05 * low)
        if s["cal"] == "floor":
            s["lows"].append(r)
            if now_ms - s["since"] >= FLOOR_MS:
                v = s["lows"]
                quiet = round(sum(v) / len(v))
                if max(v) > quiet + 6 * DB:   # something rose through it: a transmitter close by
                    s.update(cal="failed", cal_err="signal")
                else:
                    s["floor"] = quiet
                    s.update(cal="fly", since=now_ms, high=0)
        elif s["cal"] == "fly":
            f = s["floor"] or 0
            if r > f + 6 * DB:
                s["high"] = max(s["high"], r)
            elif s["high"] and r < f + 3 * DB:   # it rose and fell again: one fly-through
                s.update(peak=s["high"], cal="done", cal_at=now_ms, cal_err=None, high=0)
            elif now_ms - s["since"] > FLY_MS:
                s.update(cal="failed", cal_err="timeout")

    def pass_(self, i, peak):
        s = self.seats[i]
        if s["peak"] is None or (self.use(i)["adapt"] and s["cal"] not in ("floor", "fly")):
            s["peak"] = peak if s["peak"] is None else round(0.8 * s["peak"] + 0.2 * peak)

    def calibrate(self, seats, step, now_ms):
        for i in seats:
            s = self.seats[i]
            if step == "cancel":
                if s["cal"] in ("floor", "fly"):
                    s["cal"] = "idle"
            else:
                s.update(cal=step, since=now_ms, lows=[], high=0, cal_err=None)

    def set(self, f):
        """cmd=detect: what is left out stays. Returns an error text, or None."""
        try:
            vals = {k: int(f[k]) for k in ("linked", "seat", "own", "peak") + KEYS if k in f}
        except ValueError:
            return "numbers only"
        if not SENS[0] <= vals.get("sens", SENS[0]) <= SENS[1]:
            return "sens must be 64-2560"
        if not DROP[0] <= vals.get("drop", DROP[0]) <= DROP[1]:
            return "drop must be 16-2048"
        if not 0 <= vals.get("peak", 0) <= 4095:
            return "peak must be 0-4095"
        if "seat" not in vals and ("own" in vals or "peak" in vals):
            return "own and peak need a seat"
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
            target = s["set"]
        elif vals.get("linked"):   # every seat back on the shared settings
            for s in self.seats:
                s["own"] = False
        for k in KEYS:
            if k in vals:
                target[k] = vals[k] != 0 if k in ("auto", "adapt") else vals[k]
        return None

    def json(self, hand_ts):
        return {"linked": not any(s["own"] for s in self.seats), **self.shared,
                "seats": [{"own": s["own"], **s["set"], "enter": self.enter(i, hand_ts[i]), "exit": self.exit(i, hand_ts[i]),
                           "floor": s["floor"], "peak": s["peak"], "cal": s["cal"], "cal_at": s["cal_at"], "cal_err": s["cal_err"]}
                          for i, s in enumerate(self.seats)]}
