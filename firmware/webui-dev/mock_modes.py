"""The timer's log of its power modes for the mock server: GET /api/modes, as src/mode_json.h answers it.

Two days that end now, the same each time. Modes(kind) is one of
    days     all of it
    gap      with items missing in the middle, there again after three answers
    holes    only the newest items are there: older ones are asked for in vain
    unheard  as days, and the timer was last heard two hours ago
    undated  no start has a date
    empty    nothing logged yet
    broken   the log cannot be read
    lent     the timer is lent: 400, with a reason
    old      firmware without the log: 404
"""
import json
import time

ITEMS = 40
H = 3600000
# Hours before now, the mode from there on, what caused it, and how the level changes in an hour.
PLAN = [(44, "cable", "poe", 32), (41.4, "rest", "idle", -1.5), (38, "awake", "signal", -14), (36.5, "rest", "idle", -1.5), (34, "off", "asked", 0),
        (20, "cable", "usb", 30), (18.6, "awake", "unplugged", -14), (18.3, "rest", "idle", -1.5), (12, "awake", "race", -16), (10.5, "unknown", "power_lost", 0),
        (9, "awake", "start", -14), (8.7, "rest", "idle", -1.5), (5, "awake", "command", -14), (4.9, "rest", "idle", -1.5), (2.5, "awake", None, -14), (0.75, "rest", "idle", -1.5)]
KINDS = ("days", "gap", "holes", "unheard", "undated", "empty", "broken", "lent", "old")


class Modes:
    def __init__(self, kind="days", now=None):
        self.kind = kind if kind in KINDS else "days"
        self.asked = 0
        self.items = [] if kind == "empty" else self.log(int(1000 * (now or time.time())))

    def log(self, now):
        out, pct, boot, on = [], 22.0, 4711, now - PLAN[0][0] * H
        until = now - 2 * H if self.kind == "unheard" else now
        for i, (ago, mode, why, rate) in enumerate(PLAN):
            t, end = now - ago * H, now - PLAN[i + 1][0] * H if i + 1 < len(PLAN) else until
            if t >= until:
                break
            end = min(end, until)
            if i and PLAN[i - 1][1] in ("off", "unknown"):   # it started again: its clock begins anew
                boot, on = boot + 1, t
            step = 600000   # a battery reading each ten minutes, but its clock stands still while it is off
            at, k = t, 0
            while at < end:
                to = min(end, at + step) if mode not in ("off", "unknown") else end
                known = mode != "unknown"
                out.append({"at": len(out) * 3 + 5, "boot": boot, "ms": int(at - on), "utc": None if self.kind == "undated" else int(at), "from": None if self.kind == "undated" else "gps",
                            "mode": mode, "why": why if not k else None, **({"seat": 2} if why == "signal" and not k else {}), "for_ms": int(to - at),
                            "mv": int(3300 + 9 * pct) // 20 * 20 if known else None, "pct": round(pct) if known else None, "temp_c": 34 if known else None, "charging": mode == "cable" and pct < 100 if known else None})
                pct = max(4.0, min(100.0, pct + rate * (to - at) / H))
                at, k = to, k + 1
        out[-1].update(last=True, seen_ms=out[-1]["for_ms"], for_ms=None)
        return out[::-1]

    def answer(self, before):
        self.asked += 1
        if self.kind == "lent":
            return 400, json.dumps({"ok": False, "error": "the timer is lent"})
        works = self.kind != "broken"
        out = {"log": {"works": works, "all": self.kind not in ("gap", "holes"), "newest": self.items[0]["at"] if self.items else 0}}
        if works and before >= 0:
            older = [x for x in self.items if not before or x["at"] < before]
            page = older[:ITEMS]
            if self.kind == "gap" and self.asked <= 3 and len(page) > 20 and not before:
                page = page[:8] + [{"gap": True}] + [dict(page[20], for_ms=None)] + page[21:]
            if self.kind == "holes" and before:
                page = [{"gap": True}]
            out.update(items=page, more=len(older) > ITEMS)
        return 200, json.dumps(out)
