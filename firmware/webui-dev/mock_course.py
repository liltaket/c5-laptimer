"""A course of several timers and its splits (/api/course and /api/splits of the base station, basestation/common/course_board.h)
for the mock. The lap timer's passes are the mock's; the other timers' are made up here, at a few parts of a lap.
"""

import json
import random

MAX, LAPS, AT_ONCE = 5, 160, 40
HEARD_MS, LATE_MS = 1200, 7000   # until another timer has told a pass, and with case=waiting
TOP_MPS = 250 / 3.6
CASES = ("none", "several", "order", "waiting", "correct", "gone", "unsure", "quick")


class Course:
    def __init__(self):
        self.old = False      # /mock/course?old=1: a base station without it
        self.deaf = False     # /mock/course?deaf=1: only the lap timer is heard, as a base station that follows one timer
        self.follow = "up"    # /mock/course?follow=none: it follows only the one in use, and has no /api/timers; down, channel, room or gone: what the second one is, of the course or, without one, of those it holds
        self.beside = {}      # /mock/timers?id=&..: what is told of one that is followed beside the one in use, by its id
        self.speed = "none"   # /mock/timers?speed=fast, range or empty (it has only one now); none: a base station that does not tell
        self.bare = False     # /mock/timers?bare=1: a base station that does not tell what they run on, nor how well they are heard
        self.room = True      # /mock/course?room=0: no memory for a course, as after a start without it
        self.timers, self.rev = [], 1
        self.fresh()

    def fresh(self):
        self.laps, self.n, self.out, self.cases, self.next, self.run, self.now = {}, 0, set(), {}, [], None, 0   # laps: (seat, start) -> what is told of it

    def scene(self, name, ids):
        """two, three or none: a course of the timers with these ids."""
        n = {"two": 2, "three": 3}.get(name, 0)
        names, metres = ("Start", "Tunnel", "Hairpin"), (60.0, None, None) if n == 2 else (60.0, 35.5, None)
        self.set([{"id": id, "name": name, "m": m} for id, name, m in zip(ids[:n], names, metres)])

    def set(self, timers):
        self.timers, self.rev = timers, self.rev + 1
        self.fresh()

    def text(self):
        """As it is kept in /api/kept."""
        if not self.timers:
            return ""
        return json.dumps("&".join([f"n={len(self.timers)}"] + [f"{k}{i}={v}" for i, t in enumerate(self.timers) for k, v in (("id", t["id"]), ("name", t["name"]), ("m", t["m"])) if v]), ensure_ascii=False)

    def change(self, f):
        """A POST: None, or why not."""
        n = f.get("n", "")
        if not n.isdigit() or int(n) == 1 or int(n) > MAX:
            return "need n: 2 to 5 timers, or 0 for no course"
        timers = []
        for i in range(int(n)):
            id, name, m = f.get(f"id{i}") or None, f.get(f"name{i}", ""), f.get(f"m{i}") or None
            if id is None and i:
                return "need an id for each timer, as /api/pair has it; only the lap timer may be without"
            if len(name.encode()) > 20 or any(c in '"\\&' or ord(c) < 32 for c in name):
                return "a name is 20 bytes at most, without quotes or &"
            try:
                m = None if m is None else float(m)
            except ValueError:
                m = 0
            if m is not None and not (1 <= m <= 5000 and abs(m * 10 - round(m * 10)) < 1e-6):
                return "metres are 1 to 5000, with one decimal at most"
            timers.append({"id": id, "name": name, "m": m})
        if len({t["id"] for t in timers}) < len(timers):
            return "a timer is on the course once"
        if timers and not self.room:
            return "not enough memory for a course now: the laps go on without splits"
        same = [t["id"] for t in timers] == [t["id"] for t in self.timers]
        if same:
            self.timers, self.rev = timers, self.rev + 1
        else:
            self.set(timers)
        return None

    def step(self, now, run, boot, passes, slots, rounds, min_ms, max_ms, off_m):
        """The laps as they are now, from the lap timer's passes. off_m: how far off a pass may be in metres, None: not known."""
        self.off_m = off_m
        if not self.timers:
            return
        if (run, boot) != self.run:
            cases = self.next
            self.fresh()
            self.run, self.next = (run, boot), cases
        self.now = now
        made = {}
        for seat in range(8):
            last = None   # {ms, id, round}: the pass a lap began with
            for p in [p for p in passes if p["seat"] == seat and p["boot"] == boot and f"{seat}:{p['ms']}" not in self.out]:
                r = next((r for r in rounds if p["ms"] >= r["start"] and (r["end_ms"] is None or p["ms"] <= r["end_ms"])), None)
                if (r and r["n"]) != (last and last["round"]):
                    last = {"ms": r["start"], "id": None, "round": r["n"]} if r and not r["holeshot"] else None
                gap = last and p["ms"] - last["ms"]
                if gap is not None and gap < (r["min_lap_ms"] if r else min_ms):
                    continue
                if gap is not None and (r or gap <= max_ms):
                    made[seat, last["ms"]] = self.lap(seat, slots[seat], last, p)
                last = {"ms": p["ms"], "id": p["id"], "round": r and r["n"]}
            if last and now - last["ms"] < max_ms and (last["round"] is None or rounds[-1]["n"] == last["round"] and rounds[-1]["end_ms"] is None):
                made[seat, last["ms"]] = self.lap(seat, slots[seat], last, None)
        for key in sorted({*made, *self.laps}, key=lambda k: k[1]):
            to, had = made.get(key, {"seat": key[0], "start": key[1], "gone": True}), self.laps.get(key)
            if had is None or {k: v for k, v in had.items() if k != "n"} != to:
                self.n += 1
                self.laps.pop(key, None)
                self.laps[key] = {"n": self.n, **to}
        while len(self.laps) > LAPS:
            self.laps.pop(min(self.laps, key=lambda k: k[1]))

    def lap(self, seat, slot, a, b):
        start, end, n = a["ms"], b and b["ms"], len(self.timers)
        key = (seat, start)
        if key not in self.cases:
            done = [l["end"] - l["start"] for k, l in self.laps.items() if k[0] == seat and l.get("end")]
            self.cases[key] = (self.next.pop(0) if self.next else "", done[-1] if done else (end or start + 9000) - start)
        (case, long), rng = self.cases[key], random.Random(seat * 7919 + start)
        parts = {2: (.23,), 3: (.23, .5)}.get(n) or [.8 * i / (n - 1) for i in range(1, n)]
        told = LATE_MS if case == "waiting" else HEARD_MS
        at = [start + round(long * x * rng.uniform(.96, 1.05)) for x in parts]
        if case == "unsure":
            at[0] = start + 180
        if case == "quick":
            at[0] = start + round((at[0] - start) * .7)   # faster than the pilot has flown it before
        if case == "correct" and self.now < at[0] + 6000:
            at[0] += 240   # corrected by a pass that was told late
        stop = end if end is not None else self.now
        heard = [t < stop and self.now >= t + told and not self.deaf for t in at]
        edges, seen = [start, *at, end], [True, *heard, end is not None]
        legs = []
        for i in range(n):
            if a["id"] is None and i == 0:
                legs.append({"why": "start"})
            elif not (seen[i] and seen[i + 1]):
                missed = not self.deaf and end is not None and any(k in (i, i + 1) and t >= end for k, t in enumerate(at, 1))
                legs.append({"why": "none" if missed else "waiting" if end is not None else "flying"})
            elif case in ("none", "several", "order") and i < 2:
                legs.append({"why": case})
            else:
                ms, m = edges[i + 1] - edges[i], self.timers[i]["m"]
                leg = {"ms": ms, "sure": 1000 * m / ms <= TOP_MPS if m else ms >= 2000}
                if m:
                    mps, off = 1000 * m / ms, self.off_m
                    leg |= {"mps": round(mps, 2), "mps_err": off and round(mps * off / m, 2),
                            "mps_sure": bool(leg["sure"] and off and m >= 10 * off), "mps_board": bool(leg["sure"] and off and m >= 20 * off)}
                legs.append(leg)
        if case == "gone" and end is not None and self.now > end + 5000:
            return {"seat": seat, "start": start, "gone": True}
        return {"seat": seat, "mhz": slot["f"], "start": start, "end": end, "from": a["id"], "to": b and b["id"], "legs": legs}

    def tag(self):
        return f"{self.run[0] if self.run else 0}.{self.n}"

    def json(self, stored=False):
        """stored: a course is kept, with or without memory to follow it."""
        return {"ok": True, "rev": self.rev, "max": MAX, "timers": [{**t, "heard": None if self.deaf and i else max(self.now - 1500, 0)} for i, t in enumerate(self.timers)],
                **({"no_room": True} if stored and not self.timers else {})}

    def followed(self, held, use, starts, others=(), back=None, start=(True, None)):
        """/api/timers: which of the timers it holds a base station follows, and those of others near by.
        start: whether Start can be pressed on the one in use, and why not."""
        out, alone = [], (self.timers if len(self.timers) > 1 else held)[1:2]
        for t in held:
            second = any(t["id"] == x["id"] for x in alone)
            apart = second != any(use == x["id"] for x in alone)   # on another channel than the one in use
            why = self.follow if self.follow == "channel" and apart or self.follow == "room" and second else None
            if second and self.follow == "gone":
                continue
            boot, run = starts.get(t["id"], (2395, 91823))
            row = {"id": t["id"], "name": t["name"], "use": t["id"] == use, "why": why, "board": self.beside.get(t["id"], {}).get("board"),
                   "mine": t["mine"], "owner": t["owner"], "guest": t["guest"] and dict(t["guest"], age_s=3), "owner_seats": t["owner_seats"]}
            can, no = (False, "guest") if t["guest"] else start if t["id"] == use else (not why, why and "link")
            row |= {"start": can, "start_why": no}
            if not why:
                it = {"up": True, "bat_pct": 81, "battery": True, "source": "battery", "low": False, "turning_off": False, "resting": False, "charge": "none", "snr": 6.0, "loss": 0, **self.beside.get(t["id"], {})}
                up = it["up"] and not (second and self.follow == "down") and not t["guest"]
                if t["guest"]:   # nothing is known of it but what the friend's dongle says
                    it |= {k: None for k in ("bat_pct", "battery", "source", "low", "turning_off", "resting", "charge", "loss")}
                if not self.bare:
                    way = {"loss": it["loss"], "snr": it["snr"]}   # not heard any more: all of it stays as it was told last
                    row |= {"age": 180 if up else 12000 if t["guest"] else 200000, **{k: it[k] for k in ("bat_pct", "battery", "source", "low", "turning_off", "resting", "charge")}, "to_timer": way | {"snr": None} if t["guest"] else way, "from_timer": way}
                row |= {"up": up, "boot": boot if up else 0, "run": run, "next": 57 if up else 1, "sent_to": self.now if up else None, "race": 0}
            out.append(row)
        return {"ok": True, "max": 4, "near": self.speed == "fast", **({"speed": self.speed or None} if self.speed != "none" else {}), **({} if self.bare else {"snr_floor": -15.0}), "timers": out, "others": list(others), "back": back}

    def splits(self, since):
        news = sorted((l for l in self.laps.values() if l["n"] > since), key=lambda l: l["n"])
        run, boot = self.run or (0, 0)
        return {"ok": True, "run": run, "boot": boot, "course": self.rev, "next": news[:AT_ONCE][-1]["n"] if news else min(since, self.n),
                "more": len(news) > AT_ONCE, "laps": news[:AT_ONCE], "best": self.best()}

    def best(self):
        out = []
        for seat in range(8):
            done, legs = [l for l in self.laps.values() if l["seat"] == seat and l.get("end")], []
            for i in range(len(self.timers)):
                g = [(l["legs"][i], l["start"]) for l in done]
                ms, mps = [x for x in g if x[0].get("sure")], sorted((x for x in g if x[0].get("mps_board")), key=lambda x: -x[0]["mps"])
                quick = min(ms, key=lambda x: x[0]["ms"], default=None)
                fast = next((x for x, y in zip(mps, [*mps[1:], None]) if not y or x[0]["mps"] <= 1.1 * y[0]["mps"]), None)   # a record needs company
                legs.append({**({"ms": quick[0]["ms"], "ms_start": quick[1]} if quick else {}), **({"mps": fast[0]["mps"], "mps_start": fast[1]} if fast else {})})
            if any(legs):
                out.append({"seat": seat, "legs": legs})
        return out
