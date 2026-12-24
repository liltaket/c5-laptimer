"""The base station's /api/kept for the mock (basestation/common/kept.h): people and settings, as items
the page writes and every page on this base station reads. In memory only.
"""

import json
import re
import secrets

MAX, ITEMS, VALUE = 12000, 250, 2000
OWN = {"course"}   # what the base station itself writes
KEY = re.compile(r"[A-Za-z0-9_./-]{1,40}")


class Kept:
    def __init__(self):
        self.old = False      # /mock/kept?old=1: a base station without it
        self.max = MAX        # /mock/kept?max=
        self.error = None     # /mock/kept?error=
        self.wipe()

    fail = ""   # /mock/kept?fail=1: no memory to hand it out; damaged: its first line is cut

    def wipe(self):
        """As a new base station, or one whose flash was erased."""
        self.store, self.run, self.rev, self.start, self.items = secrets.token_hex(4), secrets.token_hex(4), 0, 0, {}   # items: key -> (rev, value)
        self.flash = (0, {})

    def save(self):
        self.flash = (self.rev, dict(self.items))

    def restart(self):
        """Power off and on: what was not saved is gone."""
        if not self.flash[0]:
            return self.wipe()
        self.start, items = self.flash
        self.run, self.items, self.rev = secrets.token_hex(4), dict(items), self.start

    def set(self, key, value):
        """The base station's own code: an item, or none without a value."""
        if self.items.get(key, (0, ""))[1] != value:
            self.rev += 1
            self.items.pop(key, None)
            if value:
                self.items[key] = (self.rev, value)

    def tag(self):
        return f"{self.run}-{self.rev}"

    def used(self, items):
        return sum(len(k.encode()) + len(v.encode()) + 8 for k, (_, v) in items.items())

    def head(self, **more):
        return {**more, "store": self.store, "tag": self.tag(), "rev": self.rev, "from": self.start, "used": self.used(self.items), "max": self.max,
                "saved": self.flash[1] == self.items, "error": self.error}

    def text(self):
        return "".join([json.dumps(self.head()) + "\n"] + [f"{k}\t{rev}\t{v}\n" for k, (rev, v) in self.items.items()])

    def change(self, store, body, read=""):
        """A POST: (status, answer)."""
        def no(code, error, **more):
            return code, {"ok": False, "error": error, **more}
        if store != self.store:
            return no(409, "another list", store=self.store, rev=self.rev)
        if read and read != self.tag():
            return no(409, "changed since it was read", tag=self.tag())
        try:
            lines = body.decode().split("\n")
        except UnicodeDecodeError:
            return no(400, "not UTF-8")
        if len(body) > 2 * MAX:
            return no(413, "too much at once")
        items, changed = dict(self.items), False
        for line in lines:
            if not line:
                continue
            key, tab, value = line.partition("\t")
            if not tab or not KEY.fullmatch(key):
                return no(400, "a line is key, tab, value")
            if len(value.encode()) > VALUE or re.search(r"[\x00-\x1f\x7f]", value):
                return no(400, "a value is at most 2000 bytes without control characters")
            if key in OWN:
                return no(400, "that key is the dongle's to write")
            if items.get(key, (0, ""))[1] == value:
                continue
            changed = True
            items.pop(key, None)
            if value:
                items[key] = (self.rev + 1, value)   # last in the list, as there
        over = self.used(items) - self.max
        if over > 0:
            return no(413, "no room", over=over)
        if len(items) > ITEMS:
            return no(413, "no room", over=0)
        was = self.tag()
        if changed:
            self.items, self.rev = items, self.rev + 1
        return 200, {**self.head(ok=True), "was": was}
