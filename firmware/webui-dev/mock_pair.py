"""/api/pair for the mock: the base station's (basestation/common/pairs.h) and the timer's own
(firmware/src/pair_api.h). Nothing is exchanged: the steps follow one another in time, and what is
around is what /mock/pair says. A friend's timer, `mine`, `guest`, `only_own`, do=guest, do=take, do=stop
and do=only are as the base station is to have them."""
import random
import time

COLOURS = ("red", "yellow", "blue", "white")
WHY = {"own": "only its owner can use it", "round": "a round is running",
       "update": "it is being updated", "old": "it needs newer firmware"}
OTHERS_S = 120   # how long one that is not heard any more is told of
NOT_ANSWERED = "the timer did not answer: it may still hold the pair"


def good_name(name):
    return len(name.encode()) <= 24 and not any(c in '"\\&' or ord(c) < 32 or ord(c) == 127 for c in name)


GUEST_THERE = "a friend uses the timer: take it back first"


def uses(by, round=False, off=()):
    """The friend who uses one's own timer. off: one's channels that are not counted meanwhile, None: not known."""
    return {"by": by, "round": round, "back": False, "off": off if off is None else list(off)}


def timer(id, name="", owner=None, guest=None, round=False):
    """owner: whose it is, None for one's own. guest: the friend who uses one's own."""
    return {"id": id, "name": name, "mine": owner is None, "owner": owner or "", "guest": None if guest is None else uses(guest, round),
            "only_own": False if owner is None else None, "owner_seats": None}


def other(id, owner, rssi, why=None, flew_s=None, guest=False):
    """Somebody else's timer near by. why: a code, None when it can be used now. guest: somebody uses it."""
    return {"id": id, "rssi": rssi, "state": "busy" if why else "alone", "no": WHY.get(why), "owner": owner, "why": why, "flew_s": flew_s, "guest": guest}


class Dongle:
    MINE, KALLES = "1A2B3C4D", "77E0A102"   # the timer that the mock is, and a friend's

    def __init__(self, other):
        self.other = other     # called when another timer is followed
        self.linked = lambda: True   # whether the one in use is heard: mock_server.py knows
        self.heard = lambda id: True   # and any of them
        self.picture = True    # the files of web/timer/ are served
        self.older = False     # a timer with firmware from before pairing is near: known after a search
        self.heard_older = False
        self.ota = self.waits = None           # mock_server.py gives it the update
        self.aside, self.aside_s = None, 300   # {id, until, sent}: the timer in use waits, so that the older one can be heard and updated
        self.same_boot = False   # the next timer's start has the same number as this one's: each counts its own
        self.empty = False       # nobody flies at the next timer
        self.no_id = False       # /api/state does not name the timer
        self.no_age = False    # firmware that does not say how long the timer has shown its row
        self.find_s, self.key_s, self.row_s, self.add_s, self.join_s, self.stop_s, self.hear_s = 6, 1.2, 20, 1.5, 2, 3, 2
        self.fail = None       # {step: why}: the next exchanging, adding, joining, stopping or forgetting ends so
        self.asked = []
        self.scene("new")

    def scene(self, name):
        """What it holds and what is around: new, one, friend (Kalle's is in use), guest and guestround (Alex uses its own), many, three,
        two, four, full, damaged, pending, freed (its own says that it has no owner), or none around."""
        self.owner, self.timers, self.use, self.pending, self.damaged, self.aside = "", [], None, None, 0, None
        self.before = self.returned = None      # its own that was in use before a friend's; {id, owner, why, at}: one that is gone
        self.only_own, self.owner_seats = False, 0b111   # which seats of a friend's are its owner's
        self.searched = float("-inf")   # when a search last heard the others'
        self.around = [{"id": self.MINE, "rssi": -48, "state": "free", "no": None, "owner": ""}]
        self.step, self.why, self.at, self.target, self.row, self.found = "idle", None, 0.0, None, None, []
        kalles = other(self.KALLES, "Kalle", -71)
        if name == "none":
            self.around = []
        elif name == "damaged":
            self.damaged = 1
        elif name != "new":
            self.owner, self.around = "Bruno", [{"id": "0C0C0C0C", "rssi": -55, "state": "free", "no": None, "owner": ""}, kalles]
            friends, back = timer(self.KALLES, owner="Kalle"), "5D5D5D5D"
            self.timers = {
                "friend": [friends], "guest": [timer(self.MINE, guest="Alex")], "guestround": [timer(self.MINE, guest="Alex", round=True)],
                "many": [timer(self.MINE, "Start gate"), friends, timer(back, "Back field", guest="Ann")],
                "three": [timer(self.MINE, "Start gate"), timer(self.KALLES), timer(back, "Back field")],
                "two": [timer(self.MINE, "Start gate"), timer(back, "Back field")],
                "four": [timer(self.MINE, "Start gate"), timer(back, "Back field"), timer(self.KALLES, "Long straight"), timer("0C0C0C0C", "Hairpin")],
                "full": [timer(self.MINE, "Start gate")] + [timer(f"0000000{i}", f"Gate {i}") for i in range(2, 9)],
            }.get(name, [timer(self.MINE)])
            self.use = self.timers[0]["id"]
            if name == "pending":
                self.pending = "0C0C0C0C"
            if name == "freed":
                self.around.append({"id": self.MINE, "rssi": -48, "state": "free", "no": None, "owner": ""})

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
                self.step, self.heard_older, self.searched = "idle", self.older, time.monotonic()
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
            self.timers.append(timer(self.pending))
            self.around = [f for f in self.around if f["id"] != self.pending]
            if self.aside:   # the one that waited is in use again
                self.back()
            elif not self.use or not self.linked():   # one that works goes on counting
                self.follow_timer(self.pending)
            self.pending, self.step = None, "added"
        elif self.step == "joining" and t > self.join_s:
            if fails:
                self.fail = None
                return self.ends(fails)
            near = next(f for f in self.around if f["id"] == self.target)
            self.timers = [x for x in self.timers if x["mine"]] + [timer(self.target, owner=near["owner"]) | {"owner_seats": self.owner_seats}]   # one friend's at a time
            self.before, self.step, self.returned = self.use if self.held(self.use) else self.before, "idle", None
            self.follow_timer(self.target)
        elif self.step == "stopping" and t > self.stop_s:
            if fails:
                self.fail = None
                return self.ends(fails)
            self.step = "idle"
            self.leaves(self.target)
        elif self.step == "forgetting" and t > self.key_s:
            if fails:
                self.fail = None
                return self.ends(fails)
            self.drop(self.target)
            self.step = "idle"

    def left(self):
        return self.row_s

    def leaves(self, id):
        """The friend who used it is done, and it is one's own again."""
        self.held(id)["guest"] = None
        if id == self.use:
            self.other(True)

    def used(self, by, round, off):
        """/mock/pair?guest=: who uses the one in use, "" for nobody. Asked for, it comes back when the round is over."""
        t = self.held(self.use)
        if not by or t["guest"] and t["guest"]["back"] and not round:
            return self.leaves(self.use)
        t["guest"] = uses(by, round, off) | {"back": bool(t["guest"] and t["guest"]["back"])}

    def friend(self, why, flew_s=None, guest=False):
        """How Kalle's timer is now: alone (it can be used) or a code. taken, other, restart or silent: why the one used here is gone."""
        gone = why in ("taken", "other", "restart", "silent")
        now = other(self.KALLES, "Kalle", -71, None if gone or why == "alone" else why, flew_s, guest or why == "other")
        self.around = [f for f in self.around if f["id"] != self.KALLES] + [now]
        if self.searched > float("-inf"):
            self.searched = time.monotonic()   # heard again, as by another search
        if gone and self.held(self.KALLES):
            self.returned = {"id": self.KALLES, "owner": "Kalle", "why": why, "at": time.monotonic()}
            self.drop(self.KALLES)

    def others(self):
        """/api/timers: somebody else's near by. Told of when none of its own answers, and after a search."""
        use = self.held(self.use)
        if self.only_own:
            return []
        if use and use["mine"] and self.linked() and not self.silent() and time.monotonic() - self.searched > OTHERS_S:
            return []
        return [{"id": f["id"], "owner": f["owner"], "alone": f["state"] == "alone", "why": f["why"], "flew_s": f["flew_s"], "guest": f["guest"], "rssi": f["rssi"], "age_s": 5}
                for f in self.around if f["state"] in ("alone", "busy") and not self.held(f["id"])]

    def back_now(self):
        r = self.returned
        return {k: r[k] for k in ("id", "owner", "why")} if r and time.monotonic() - r["at"] < 60 else None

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
            self.follow_timer(self.before if self.held(self.before) else self.timers[0]["id"] if self.timers else None)

    def json(self):
        self.follow()
        for t in self.timers:   # heard at last, and told
            if t["mine"] and t["only_own"] is None and self.heard(t["id"]):
                t["only_own"] = self.only_own
        closed = self.damaged and not self.use
        return {"ok": True, "state": "paired" if self.use else "damaged" if closed else "unpaired", "id": self.use, "khz": 2482600 if self.use else 2482000,
                "aside": self.aside and {"id": self.aside["id"], "left_s": max(0, round(self.aside["until"] - time.monotonic()))},
                "owner": self.owner, "pending": self.pending, "damaged": self.damaged, "older": self.heard_older, "step": self.step, "why": self.why,
                "step_id": None if self.step in ("idle", "finding") else self.pending if self.step == "adding" else self.target,
                "only_own": self.only_own, "timers": [dict(t, use=t["id"] == self.use, guest=t["guest"] and dict(t["guest"], age_s=3)) for t in self.timers],
                "found": [{k: f[k] for k in ("id", "rssi", "state", "no", "owner")} for f in self.found],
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
        if do not in ("find", "blink", "add", "use", "guest", "take", "stop", "only", "forget", "aside"):
            return "need do=find, blink, add, cancel, use, guest, take, stop, only, forget, aside, name or owner"
        if do == "only":   # each of its own is told when it is heard next
            if f.get("on") not in ("0", "1"):
                return "need on=0 or 1"
            self.only_own = f.get("on") == "1"
            self.found = [x for x in self.found if not self.only_own or x["state"] in ("free", "mine")]
            for t in self.timers:
                t["only_own"] = (self.only_own if self.heard(t["id"]) else None) if t["mine"] else None
            return None
        if hold:
            return hold
        if self.step in ("adding", "joining", "stopping", "forgetting"):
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
        elif do in ("blink", "use", "guest") and not id:
            return "need id"
        elif do == "guest":
            near = next((f for f in self.around if f["id"] == id), None)
            if self.pending:
                return "a timer may have been added: add it again or give it up first"
            if not near or near["state"] != "alone":
                return near and near["no"] or "it is not heard now"
            self.target = id
            self.go("joining")
        elif do == "blink":
            if self.held(id):
                return "this base station has it already: use it, or forget it here first"
            if any(f["id"] == id and f["owner"] for f in self.around):
                return "it has an owner"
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
            elif do in ("stop", "take"):
                guest = self.held(id)["guest"]   # nobody there: nothing to take back, and no fault
                if not self.held(id)["mine"]:
                    return "only its owner may"
                self.follow_timer(id)
                if guest:
                    guest["back"] = True
                    if do == "stop" or not guest["round"]:
                        self.target = id
                        self.go("stopping")
            elif f.get("alone") or not self.held(id)["mine"]:
                self.drop(id)
            elif self.held(id)["guest"]:
                return GUEST_THERE
            else:
                self.target = id
                self.go("forgetting")
        return None

    def radio(self):
        """The radio is used for this: no command for the timer is taken."""
        return self.step in ("finding", "exchanging", "row", "adding")

    def silent(self):
        """The link is: the radio is used for this, or a friend uses the timer."""
        t = self.held(self.use)
        return bool(self.radio() or self.step in ("joining", "stopping") or t and t["guest"] or self.damaged and not t or self.aside and not self.older)


class Timer:
    ROW_S = 60

    def __init__(self):
        self.state, self.owner, self.guest = "unpaired", "", None
        self.row_at = self.tried_at = None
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
        else:
            self.state, self.owner = "paired", self.by
            self.made += 1

    def json(self):
        row = self.left(self.row_at, self.ROW_S)
        look = "row" if row else "tried" if self.left(self.tried_at, 10) else "none"
        return {"ok": True, "state": self.state, "id": Dongle.MINE, "owner": self.owner, "guest": self.guest, "khz": 2482600,
                "look": look, "row": self.row if row else None, "row_s": row, "made": self.made, "erased": self.erased,
                "mock": self.asked[-40:]}

    def act(self, f, racing):
        do = f.get("do")
        self.asked.append(dict(f))
        if do != "remove":
            return "need do=remove"
        if racing:
            return "a race is running"
        self.state, self.owner, self.guest = "unpaired", "", None
        return None
