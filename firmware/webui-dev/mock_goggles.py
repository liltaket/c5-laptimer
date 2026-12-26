"""The base station's /api/goggles for the mock (basestation/common/goggles.h): it keeps what it
is told and refuses what the real one refuses, but works out no laps and sends nothing.
"""

import re

SEATS, PILOTS, ROWS = 8, 16, 18
MAX_LAP = 3600000
ID = re.compile(r"[A-Za-z0-9_-]{1,24}")


class Goggles:
    def __init__(self):
        self.row, self.min_lap, self.max_lap = 4, 4000, 60000
        self.pilots = {}               # id -> what was given for the UID
        self.seats = [None] * SEATS
        self.best = {}                 # id -> ms, as a page corrected it; gone with a new session
        self.sent = 0
        self.error = None              # /mock/goggles?error=
        self.asked = []                # every change taken, for the tests

    def json(self):
        return {"row": self.row, "min_lap": self.min_lap, "max_lap": self.max_lap, "pilots": list(self.pilots), "seats": self.seats, "silent": [],
                "radio": {"on": bool(self.pilots) and not self.error, "sent": self.sent, "answered": 0, "error": self.error},
                "mock": {"asked": self.asked[-50:], "given": self.pilots, "best": self.best}}

    def change(self, f):
        """A POST's fields: all of them taken, or an error text and none."""
        pilots, seats, best, known, sent = dict(self.pilots), list(self.seats), dict(self.best), False, 0
        if "pilot" in f:
            p, known = f["pilot"], True
            if not ID.fullmatch(p):
                return "not a pilot id"
            if "uid" in f:
                b = f["uid"].split(",")
                if len(b) != 6 or not all(x.isdigit() and int(x) < 256 for x in b) or not any(int(x) for x in b):
                    return "a UID is six numbers from 0 to 255 with commas between"
                pilots[p] = f["uid"]
            elif "phrase" in f:
                if not re.fullmatch(r"([0-9a-fA-F]{2}){1,64}", f["phrase"]):
                    return "phrase is 1 to 64 bytes in hex"
                pilots[p] = bytes.fromhex(f["phrase"]).decode()
            elif "to" in f:
                to = f["to"]
                if p not in pilots:
                    return "this pilot has no goggles set"
                if not ID.fullmatch(to):
                    return "not a pilot id"
                if to in pilots:
                    return "the other pilot has goggles already"
                pilots[to] = pilots.pop(p)
                seats = [None if x == p else x for x in seats]
                best.pop(p, None)
            elif p not in pilots:
                return "no such pilot"
            elif "forget" in f:
                del pilots[p]
                seats = [None if x == p else x for x in seats]
            elif "test" in f:
                sent = 2
            elif "best" in f:
                best[p] = int(f["best"])
            else:
                return "give uid, phrase, to, forget, test or best with a pilot"
            if len(pilots) > PILOTS:
                return "no room for more pilots with goggles"
        if "seats" in f:
            ids, known = f["seats"].split(","), True
            if len(ids) != SEATS:
                return "seats is eight pilot ids with commas between"
            seats = [was if x == "*" else x if x in pilots else None for x, was in zip(ids, seats)]
        row, lo, hi = int(f.get("row", self.row)), int(f.get("min_lap", self.min_lap)), int(f.get("max_lap", self.max_lap))
        if not 0 <= row < ROWS:
            return "row must be 0 to 17"
        if not 1 <= lo <= hi <= MAX_LAP:
            return "min_lap must be 1 ms or more, and max_lap not below it"
        if "fresh" in f:
            best = {} if f["fresh"] == "1" else {k: v for k, v in best.items() if k not in f["fresh"].split(",")}
        if not known and not {"row", "min_lap", "fresh"} & set(f):
            return "nothing to change"
        self.pilots, self.seats, self.best, self.row, self.min_lap, self.max_lap = pilots, seats, best, row, lo, hi
        self.sent += sent
        self.asked.append(dict(f))
        return None
