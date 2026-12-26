"""The base station's /api/goggles for the mock (basestation/common/goggles.h): it keeps what it
is told and refuses what the real one refuses, but works out no laps and sends nothing: a line
that was sent is set with /mock/goggles.
"""

import re
import time

SEATS, PILOTS, ROWS = 8, 16, 18
MAX_LAP = 3600000
USUAL = 6                          # what is shown until something is chosen
EXAMPLE = {1: "LAP 7", 2: "12.34", 4: "+0.35", 8: "BEST 11.99", 16: "3 IN ROW 36.90"}
ID = re.compile(r"[A-Za-z0-9_-]{1,24}")


def example(show):
    return (" " if show == USUAL else "  ").join(text for bit, text in EXAMPLE.items() if show & bit)


class Goggles:
    def __init__(self):
        self.row, self.min_lap, self.max_lap = 4, 4000, 60000
        self.pilots = {}               # id -> what was given for the UID
        self.seats = [None] * SEATS
        self.show = {}                 # id -> what they show, a bit each
        self.lines = {}                # id -> (the line sent last, when)
        self.so_far = {}               # id, or "id round" -> how they stand, as a page said it last
        self.counted = None            # /mock/goggles?counted=<ms>: a pass that no page has yet
        self.silent = []               # /mock/goggles?silent=<ids>
        self.plain = False             # /mock/goggles?plain=1: a dongle without the choice
        self.sent = 0
        self.error = None              # /mock/goggles?error=
        self.asked = []                # every change taken, for the tests

    def json(self):
        show = [self.show.get(p, USUAL) for p in self.pilots]
        lines = [[self.lines[p][0], int(time.monotonic() - self.lines[p][1])] if p in self.lines else [example(n), None] for p, n in zip(self.pilots, show)]
        return {"row": self.row, "min_lap": self.min_lap, "max_lap": self.max_lap, "pilots": list(self.pilots), "seats": self.seats,
                **({} if self.plain else {"show": show, "lines": lines}), "silent": [p for p in self.silent if p in self.pilots],
                "radio": {"on": bool(self.pilots) and not self.error, "sent": self.sent, "answered": 0, "error": self.error},
                "mock": {"asked": self.asked[-50:], "given": self.pilots, "so_far": self.so_far}}

    def stands(self, f, boot, rounds):
        """so_far: how a pilot stands. The status, and the error text."""
        p, x, at = f["pilot"], f["so_far"].split(","), f.get("round")
        if len(x) != 9 or not all(v.isdigit() for v in x) or at is not None and not at.isdigit():
            return 400, "so_far is nine whole numbers"
        if int(x[0]) != boot:
            return 409, "another start of the timer"
        if self.counted is not None and int(x[1]) < self.counted:
            return 409, "a newer pass has come"
        if at is not None and (int(at) not in rounds or p not in self.seats):
            return 409, "no such round"
        self.so_far[f"{p} {at}" if at else p] = [int(v) for v in x[2:]]
        self.asked.append(dict(f))
        return 200, None

    def change(self, f, boot, rounds):
        """A POST's fields: all of them taken, or none. The status, and the error text."""
        if not self.plain and "so_far" in f and f.get("pilot") in self.pilots:
            return self.stands(f, boot, rounds)
        why = self.change_all(f)
        return (400 if why else 200), why

    def change_all(self, f):
        pilots, seats, known, sent = dict(self.pilots), list(self.seats), False, 0
        shows, lines, so_far = dict(self.show), dict(self.lines), dict(self.so_far)

        def drop(p):
            for d in (shows, lines):
                d.pop(p, None)
            for k in [k for k in so_far if k.split(" ")[0] == p]:
                del so_far[k]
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
                kept = shows.get(p)
                drop(p)
                if kept is not None:
                    shows[to] = kept
            elif p not in pilots:
                return "no such pilot"
            elif "forget" in f:
                del pilots[p]
                drop(p)
                seats = [None if x == p else x for x in seats]
            elif "show" in f and not self.plain:
                if not f["show"].isdigit() or int(f["show"]) > 31 or bin(int(f["show"])).count("1") > 3:
                    return "show is at most three of 1, 2, 4, 8 and 16"
                if shows.get(p, USUAL) != int(f["show"]):
                    shows[p] = int(f["show"])
                    lines.pop(p, None)
            elif "test" in f:
                if not self.plain and shows.get(p, USUAL) == 0:
                    return "nothing is chosen for these goggles"
                sent = 2
            else:
                return "give uid, phrase, to, forget, test, show or so_far with a pilot"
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
            so_far = {k: v for k, v in so_far.items() if " " in k or f["fresh"] != "1" and k not in f["fresh"].split(",")}
        if not known and not {"row", "min_lap", "fresh"} & set(f):
            return "nothing to change"
        self.pilots, self.seats, self.row, self.min_lap, self.max_lap = pilots, seats, row, lo, hi
        self.show, self.lines, self.so_far = shows, lines, so_far
        self.sent += sent
        self.asked.append(dict(f))
        return None

    def poke(self, q):
        """/mock/goggles, but for old=, which is the board's: error=, silent=, counted= and plain= as above; pilot=, line= and ago=: sent to them so many seconds ago."""
        self.error, self.plain = q.get("error") or None, q.get("plain") == "1"
        self.silent = [x for x in q.get("silent", "").split(",") if x]
        self.counted = int(q["counted"]) if q.get("counted") else None
        if q.get("line"):
            self.lines[q["pilot"]] = (q["line"], time.monotonic() - float(q.get("ago", 0)))
