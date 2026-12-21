"""Pass detection settings and calibration for the mock, in the API the detection
firmware (branch `detection`) gives the page, so Settings > Detection can be built and
checked without a board. The firmware owns the real rules; this follows their outline.

All levels are LapRF wire units, 64 per dB. Each seat has a quiet level (`floor`) and
the peak of its passes (`peak`). Automatic: a pass starts `sens` below the peak (never
less than 6 dB above the floor) and ends `drop` below that (never less than 3 dB above
the floor). `adapt`: the peak follows the passes. Until a seat has a peak, and with
automatic off, its hand-set trigger (the slot's t) counts, as with older firmware.
A set of settings {auto, adapt, sens, drop} is shared by all seats, or a seat uses its
own (`own`); `linked` says no seat does. A peak only learned from passes never puts the
start above the hand-set trigger; one from a fly-through or typed in does.

Calibration: `floor` listens FLOOR_MS for the quiet level and fails with "signal" when a
reading is more than 6 dB over the mean (a video transmitter on); then `fly` waits up to
FLY_MS for a fly-through and takes its peak: a rise from quiet to 12 dB or more over the
floor, not longer than FLY_LONG_MS (a drone turned on or carried beside the timer), and
not 30 dB under another seat at its top (that one's drone leaking in).
"""

DB = 64
FLOOR_MS = 2000
FLY_MS = 180000
FLY_LONG_MS = 5000
MERGE_MS = 300            # low again this long: the fly-through is over
MIN_PASS_MS = 30
FLY_MIN = 12 * DB
LEAK = 30 * DB
PEAK_STEP = 96            # an uncalibrated peak moves at most this per pass, a calibrated one PEAK_RANGE in all
PEAK_RANGE = 8 * DB
LEARN_CONF = 60
WINDOW = 400              # readings kept per seat for the quiet level (8 s at 20 ms)
SENS = (64, 2560)
DROP = (16, 2048)
FLY = {"ready": False, "high": 0, "other": 0, "high_ms": None, "low_ms": None}   # a fly-through under way
KEYS = ("auto", "adapt", "sens", "drop")


def settings():
    return {"auto": True, "adapt": True, "sens": 10 * DB, "drop": 160}


class Detect:
    def __init__(self, seats):
        self.shared = settings()
        self.fly_ms = FLY_MS   # /mock/detect?fly_ms=
        self.seats = [{"own": False, "set": settings(), "floor": None, "peak": None, "cal": "idle",
                       "cal_at": None, "cal_err": None, "cal_floor": False, "cal_peak": None, "since": 0, "lows": [],
                       "last": [0, 0], "now": 0, **FLY} for _ in range(seats)]
        self.recent = [[] for _ in range(seats)]

    def use(self, i):
        s = self.seats[i]
        return s["set"] if s["own"] else self.shared

    def enter(self, i, hand_t):
        s, u = self.seats[i], self.use(i)
        if not u["auto"]:
            return hand_t
        e = hand_t
        if s["cal_peak"] is not None or (s["peak"] is not None and s["peak"] - u["sens"] < hand_t):
            e = s["peak"] - u["sens"]
        return e if s["floor"] is None else max(s["floor"] + 6 * DB, e)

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
        a, b = s["last"]   # the middle one of three: a burst of noise in one of them is no transmitter
        s["last"], s["now"] = [b, r], r
        x = max(min(a, b), min(max(a, b), r))
        if s["cal"] == "floor":
            s["lows"].append(x)
            if now_ms - s["since"] >= FLOOR_MS:
                v = s["lows"]
                quiet = round(sum(v) / len(v))
                if max(v) > quiet + 6 * DB:   # something rose through it: a transmitter close by
                    s.update(cal="failed", cal_err="signal")
                else:
                    s.update(floor=quiet, cal_floor=True, cal="fly", since=now_ms, **FLY)
        elif s["cal"] == "fly":
            self.fly(i, x, now_ms)
            if s["cal"] == "fly" and now_ms - s["since"] > self.fly_ms:
                s.update(cal="failed", cal_err="timeout")

    def fly(self, i, x, now_ms):
        s = self.seats[i]
        if s["floor"] is None:
            return
        low = s["floor"] + FLY_MIN
        if not s["ready"] or (s["high_ms"] is None and x < low):   # quiet first: at the start, and after a rise that did not count
            if x >= low:
                s["low_ms"] = None
            elif s["low_ms"] is None:
                s["low_ms"] = now_ms
            elif now_ms - s["low_ms"] >= MERGE_MS:
                s["ready"] = True
            return
        if s["high_ms"] is None:
            s.update(high_ms=now_ms, high=0)
        if x > s["high"]:
            s.update(high=x, other=max(o["now"] for o in self.seats if o is not s))
        if x > s["floor"] + (s["high"] - s["floor"]) / 2:
            s["low_ms"] = None
            return
        if s["low_ms"] is None:
            s["low_ms"] = now_ms
        if now_ms - s["low_ms"] < MERGE_MS:
            return
        if not MIN_PASS_MS <= s["low_ms"] - s["high_ms"] <= FLY_LONG_MS or s["other"] > s["high"] + LEAK:
            s.update(FLY)
            return
        s.update(peak=s["high"], cal_peak=s["high"], cal="done", cal_at=now_ms, cal_err=None)

    def pass_(self, i, peak, conf):
        s = self.seats[i]
        if not self.use(i)["adapt"] or conf < LEARN_CONF:
            return
        if s["peak"] is None:
            s["peak"] = peak
        else:
            s["peak"] += round(max(-PEAK_STEP, min(PEAK_STEP, (peak - s["peak"]) / 4)))
        if s["cal_peak"] is not None:
            s["peak"] = max(s["cal_peak"] - PEAK_RANGE, min(s["cal_peak"] + PEAK_RANGE, s["peak"]))

    @staticmethod
    def settled(s):
        return "done" if s["cal_floor"] or s["cal_peak"] is not None else "idle"

    def calibrate(self, seats, step, now_ms):
        for i in seats:
            s = self.seats[i]
            s["cal_err"] = None
            if step == "cancel":
                if s["cal"] in ("floor", "fly", "failed"):
                    s["cal"] = self.settled(s)
            else:
                s.update(cal=step, since=now_ms, lows=[], **FLY)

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
                s["peak"] = s["cal_peak"] = vals["peak"] or None
                if s["cal"] != "floor" and (s["cal"] != "fly" or vals["peak"]):   # typed in: no fly-through needed
                    s["cal"] = self.settled(s)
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
