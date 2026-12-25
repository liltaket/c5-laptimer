"""/api/pair for the mock: the base station's (basestation/common/pairs.h) and the timer's own
(firmware/src/pair_api.h). Nothing is exchanged: the steps follow one another in time, and what is
around is what /mock/pair says. A name for a timer, `kept`, and do=take and do=forget with an id are as
the base station is to have them."""
import random
import time

COLOURS = ("red", "yellow", "blue", "white")
NOT_ANSWERED = "the timer did not answer: it may still hold the pair"


def good_name(name):
    return len(name.encode()) <= 24 and not any(c in '"\\&' or ord(c) < 32 or ord(c) == 127 for c in name)


def timer(id, owner="", borrowed=False, to=None, round=False, kept=False, name=""):
    return {"id": id, "name": name, "borrowed": borrowed, "owner": owner, "kept": None if borrowed else kept,
            "lent": None if to is None else {"to": to, "round": round}}


class Dongle:
    MINE = "1A2B3C4D"   # the timer that the mock is

    def __init__(self, other):
        self.other = other     # called when another timer is followed
        self.linked = lambda: True   # whether the one in use is heard: mock_server.py knows
        self.picture = True    # the files of web/timer/ are served
        self.older = False     # a timer with firmware from before pairing is near: known after a search
        self.heard_older = False
        self.ota = self.waits = None           # mock_server.py gives it the update
        self.aside, self.aside_s = None, 300   # {id, until, sent}: the timer in use waits, so that the older one can be heard and updated
        self.same_boot = False   # the next timer's start has the same number as this one's: each counts its own
        self.empty = False       # nobody flies at the next timer
        self.no_id = False       # /api/state does not name the timer
        self.no_age = False    # firmware that does not say how long the timer has shown its row
        self.find_s, self.key_s, self.row_s, self.add_s, self.take_s, self.hear_s = 6, 1.2, 20, 1.5, 3, 2
        self.fail = None       # {step: why}: the next exchanging, adding, taking or forgetting ends so
        self.asked = []
        self.scene("new")

    def scene(self, name):
        """What it holds and what is around: new, one, fresh, borrowed, lent, many, full, damaged, pending, again (the borrowed one
        is open for a loan again), freed (its own says that it has no owner), or none around."""
        self.owner, self.timers, self.use, self.pending, self.damaged, self.aside = "", [], None, None, 0, None
        self.around = [{"id": self.MINE, "rssi": -48, "state": "free", "no": None, "owner": ""}]
        self.step, self.why, self.at, self.target, self.row, self.found = "idle", None, 0.0, None, None, []
        kalles = {"id": "77E0A102", "rssi": -71, "state": "locked", "owner": "Kalle",
                  "no": "it has an owner: they can open it for you on its own page"}
        if name == "none":
            self.around = []
        elif name == "damaged":
            self.damaged = 1
        elif name != "new":
            self.owner, self.around = "Bruno", [{"id": "0C0C0C0C", "rssi": -55, "state": "free", "no": None, "owner": ""}, kalles]
            borrowed = timer("77E0A102", "Kalle", True)
            self.timers = {
                "borrowed": [borrowed], "again": [timer(self.MINE, kept=True), borrowed], "lent": [timer(self.MINE, to="Alex", kept=True)], "lentround": [timer(self.MINE, to="Alex", round=True, kept=True)],
                "many": [timer(self.MINE, name="Start gate", kept=True), borrowed, timer("5D5D5D5D", name="Back field", to="Ann", kept=True)],
                "two": [timer(self.MINE, name="Start gate", kept=True), timer("5D5D5D5D", name="Back field", kept=True)],
                "four": [timer(self.MINE, name="Start gate", kept=True), timer("5D5D5D5D", name="Back field", kept=True), timer("77E0A102", "Kalle", True, name="Long straight"), timer("0C0C0C0C", name="Hairpin", kept=True)],
                "full": [timer(self.MINE, name="Start gate", kept=True)] + [timer(f"0000000{i}", name=f"Gate {i}", kept=True) for i in range(2, 9)],
            }.get(name, [timer(self.MINE, kept=name != "fresh")])
            self.use = self.timers[0]["id"]
            if name == "pending":
                self.pending = "0C0C0C0C"
            if name == "freed":
                self.around.append({"id": self.MINE, "rssi": -48, "state": "free", "no": None, "owner": ""})
            if name in ("borrow", "again"):   # Kalle has opened his for somebody
                kalles.update(state="borrow", no=None)

    def held(self, id):
        return next((t for t in self.timers if t["id"] == id), None)

    def go(self, step):
        self.step, self.at, self.why = step, time.monotonic(), None

    def ends(self, why):
        self.step, self.why = "failed", why

    def follow(self):
        t = time.monotonic() - self.at
        fails = (self.fail or {}).get(self.step)
        if self.step == "finding":
            self.found = sorted(self.around, key=lambda f: -f["rssi"])[:int(t / 0.7)]
            if t > self.find_s:
                self.step, self.heard_older = "idle", self.older
        elif self.step == "exchanging" and t > self.key_s:
            if fails:
                self.fail = None
                return self.ends(fails)
            self.go("row")
            self.row = [random.choice(COLOURS) for _ in range(4)]
        elif self.step == "row" and t > self.left():
            self.ends("the time to compare the colours is over")
        elif self.step == "adding" and t > self.add_s:
            if fails:   # the pending pair stays
                self.fail = None
                return self.ends(fails)
            near = next((f for f in self.around if f["id"] == self.pending), {"owner": ""})
            self.timers.append(timer(self.pending, near["owner"], bool(near["owner"])))
            self.around = [f for f in self.around if f["id"] != self.pending]
            if self.aside:   # the one that waited is in use again
                self.back()
            elif not self.use or not self.linked():   # one that works goes on counting
                self.follow_timer(self.pending)
            self.pending, self.step = None, "added"
        elif self.step == "taking" and t > self.take_s:
            if fails:
                self.fail = None
                return self.ends(fails)
            self.held(self.target)["lent"] = None
            self.step = "idle"
            self.other(False)
        elif self.step == "forgetting" and t > self.key_s:
            if fails:
                self.fail = None
                return self.ends(fails)
            self.drop(self.target)
            self.step = "idle"

    def left(self):
        near = next((f for f in self.around if f["id"] == self.target), {"owner": ""})
        return 3 * self.row_s if near["owner"] else self.row_s   # opened over the cable

    def follow_timer(self, id):
        if self.use != id:
            was, self.use = self.use, id
            self.other(was is None, was)   # the one that was heard all along, but for the first moments

    def back(self):
        """The timer that waited is in use again."""
        id, self.aside, self.ota.timer = self.aside["id"], None, self.waits
        self.follow_timer(id)

    def tick(self, ota):
        """How long it waits: until the older one runs its new firmware for good, or for as long as nothing is done."""
        a, now = self.aside, time.monotonic()
        if not a:
            return
        if ota.step not in ("idle", "done", "failed"):
            a.update(sent=True, until=now + self.aside_s)
        elif a["sent"] and ota.step == "done" and not ota.timer["on_trial"]:
            self.older = False
            self.around.append({"id": "01DE0001", "rssi": -45, "state": "free", "no": None, "owner": ""})
            self.back()
        elif now > a["until"]:
            self.back()

    def drop(self, id):
        self.timers.remove(self.held(id))
        if self.use == id:
            self.follow_timer(self.timers[0]["id"] if self.timers else None)

    def json(self):
        self.follow()
        closed = self.damaged and not self.use
        return {"ok": True, "state": "paired" if self.use else "damaged" if closed else "unpaired", "id": self.use, "khz": 2482600 if self.use else 2482000,
                "aside": self.aside and {"id": self.aside["id"], "left_s": max(0, round(self.aside["until"] - time.monotonic()))},
                "owner": self.owner, "pending": self.pending, "damaged": self.damaged, "older": self.heard_older, "step": self.step, "why": self.why,
                "timers": [dict(t, use=t["id"] == self.use, lent=t["lent"] and dict(t["lent"], age_s=3)) for t in self.timers], "found": self.found,
                "row": self.row if self.step == "row" else None, **({} if self.no_age else {"row_ms": round((time.monotonic() - self.at) * 1000) if self.step == "row" else 0}), "left_s": max(0, round(self.left() - time.monotonic() + self.at)) if self.step == "row" else 0,
                "mock": self.asked[-40:]}

    def act(self, f, hold):
        """A POST's fields: None, or why not."""
        self.follow()
        self.asked.append(dict(f))
        do, id = f.get("do"), f.get("id")
        if do == "cancel":
            if f.get("alone"):
                self.pending = None
            self.step, self.why = "idle", None
            return None
        if do in ("owner", "name"):
            if not good_name(f.get("name", '"')):
                return "need name: 24 bytes at most, without quotes or &"
            if do == "owner":
                self.owner = f["name"]
            elif not self.held(id):
                return "not paired with it"
            else:
                self.held(id)["name"] = f["name"]
            return None
        if do not in ("find", "blink", "add", "use", "take", "forget", "aside"):
            return "need do=find, blink, add, cancel, use, take, forget, aside, name or owner"
        if hold:
            return hold
        if self.step in ("adding", "taking", "forgetting"):
            return "the timer is still being asked"
        if do == "aside":
            if not self.use and not self.aside:
                return "no timer is in use"
            if self.radio() or self.pending:
                return "a timer is being paired"
            was, self.aside = self.use, {"id": self.use or self.aside["id"], "until": time.monotonic() + self.aside_s, "sent": False}
            if was:
                self.waits = dict(self.ota.timer)   # what /api/ota says of it: the older one is another
                self.use = None
                self.other(False, was)
        elif do == "add":
            if self.step == "row":
                self.pending = self.target
            elif not self.pending:
                return "no row of colours to add"
            self.go("adding")
        elif do == "find":
            self.found, self.heard_older = [], False
            self.go("finding")
        elif do in ("blink", "use") and not id:
            return "need id"
        elif do == "blink":
            if self.held(id):
                return "this base station has it already: use it, or forget it here first"
            if len(self.timers) >= 8:
                return "it holds eight timers, the most it can: forget one first"
            if self.pending:
                return "a timer may have been added: add it again or give it up first"
            self.target = id
            self.go("exchanging")
        elif do == "forget" and f.get("damaged"):
            self.damaged = 0
        else:
            id = id or self.use
            if not self.held(id):
                return "not paired with it"
            self.step, self.why = "idle", None
            if do == "use":
                if self.aside:
                    self.aside = None
                    self.ota.timer = self.waits
                self.follow_timer(id)
            elif do == "take":
                if self.held(id)["borrowed"]:
                    return "it is borrowed: give it back with do=forget"
                self.follow_timer(id)
                self.target = id
                self.go("taking")
            elif f.get("alone"):
                self.drop(id)
            elif self.held(id)["lent"]:
                return "it is lent: take it back first"
            else:
                self.target = id
                self.go("forgetting")
        return None

    def radio(self):
        """The radio is used for this: no command for the timer is taken."""
        return self.step in ("finding", "exchanging", "row", "adding")

    def silent(self):
        """The link is: the radio is used for this, or somebody else has the timer."""
        t = self.held(self.use)
        return bool(self.radio() or self.step == "taking" or t and t["lent"] or self.damaged and not t or self.aside and not self.older)


class Timer:
    OPEN_S, ROW_S = 600, 60

    def __init__(self):
        self.state, self.owner, self.kept, self.lent = "unpaired", "", False, None
        self.open_at = self.row_at = self.tried_at = None
        self.by, self.row, self.made, self.erased = "", None, 0, False
        self.asked = []

    def left(self, at, s):
        return 0 if at is None else max(0, round(s - time.monotonic() + at))

    def exchange(self, by):
        """A dongle presses Blink; then paired(True) or (False)."""
        self.by, self.row, self.row_at = by, [random.choice(COLOURS) for _ in range(4)], time.monotonic()

    def paired(self, good):
        self.row_at = None
        if not good:
            self.tried_at = time.monotonic()
        elif self.state == "paired":
            self.lent = {"to": self.by}
        else:
            self.state, self.owner, self.kept = "paired", self.by, False
        if good:
            self.made += 1
            self.open_at = None

    def json(self):
        row, open_s = self.left(self.row_at, self.ROW_S), self.left(self.open_at, self.OPEN_S)
        look = "row" if row else "tried" if self.left(self.tried_at, 10) else "open" if open_s else "none"
        return {"ok": True, "state": self.state, "id": Dongle.MINE, "owner": self.owner, "kept": self.kept, "lent": self.lent, "khz": 2482600,
                "open_s": open_s, "look": look, "row": self.row if row else None, "row_s": row, "made": self.made, "erased": self.erased,
                "mock": self.asked[-40:]}

    def act(self, f, racing):
        do = f.get("do")
        self.asked.append(dict(f))
        if do in ("open", "remove") and racing:
            return "a race is running"
        if do == "open":
            self.open_at = time.monotonic()
        elif do == "close":
            self.open_at = None
        elif do == "keep":
            if self.state != "paired":
                return "it has no owner"
            self.kept = True
        elif do == "remove":
            if self.kept:
                return "its owner is kept: only their dongle can remove them"
            self.state, self.owner, self.lent = "unpaired", "", None
        else:
            return "need do=open, close, keep or remove"
        return None
