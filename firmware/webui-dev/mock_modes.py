"""The timer's log of its power modes for the mock server: GET /api/modes.

The answers are the firmware's own: modes_host.cpp runs the code that saves the
log, copies it to the base station and writes the answer. It is built here with
$CXX or g++, and again when any of its sources changed. What the timer did,
each kind the same each time and ending now:
    days       two days, with a run that ended without a word and one turned off
    gap        as days, but the base station was out of reach for some hours: the
               newest is copied first, the rest after three answers
    unheard    as days, and the timer was last heard two hours ago
    undated    as days, and the time was never known
    hidden     one start of three never learned the time
    late       the timer has just started again and does not know the time yet
    crash      a crash and a restart, seconds long
    loose      a loose plug: more changes in an hour than are saved
    flat       the battery ran flat
    nobattery  on a cable, with no battery
    long       20 days: the base station has room for the newest ones only
    empty      nothing there: a borrowed timer, an older one, or not read yet
    broken     the log cannot be read
    lent       the timer's own page while it is lent: 400, with a reason
    old        firmware without the log: 404
"""
import hashlib
import json
import os
import subprocess
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.join(HERE, "..", "..")
SOURCES = ["firmware/webui-dev/modes_host.cpp", "basestation/common/lap_copy.cpp"] + [
    f"firmware/src/{x}.cpp" for x in ("lap_store", "lap_saver", "mode_record", "mode_saver", "mode_json", "wall_time", "form")]
KINDS = ("days", "gap", "unheard", "undated", "hidden", "late", "crash", "loose", "flat", "nobattery", "long", "empty", "broken", "lent", "old")
LENT = "the timer is lent: what it has saved is its owner's"   # webui.cpp


def host():
    """The program, built if it is not there yet."""
    h = hashlib.sha256()
    for folder in ("firmware/webui-dev", "firmware/src", "firmware/test", "basestation/common"):
        for name in sorted(os.listdir(os.path.join(REPO, folder))):
            if name.endswith(".h") or f"{folder}/{name}" in SOURCES:
                with open(os.path.join(REPO, folder, name), "rb") as f:
                    h.update(name.encode() + b"\0" + f.read())
    folder = os.path.join(REPO, "firmware/.pio/test")
    out = os.path.join(folder, f"modes_host-{h.hexdigest()[:16]}")
    if not os.path.exists(out):
        os.makedirs(folder, exist_ok=True)
        part = f"{out}.{os.getpid()}"   # several mock servers may start at once
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-I", os.path.join(REPO, "firmware/src"),
                        *(os.path.join(REPO, s) for s in SOURCES), "-o", part], check=True)
        os.replace(part, out)
    return out


class Modes:
    def __init__(self, kind="days", dongle=True):
        if kind not in KINDS:
            raise ValueError(f"no such kind: {kind}")
        self.kind, self.where = kind, "dongle" if dongle else "timer"
        self.now, self.asked = int(1000 * time.time()), 0

    def answer(self, before):
        self.asked += 1
        if self.kind == "lent":
            return 400, json.dumps({"ok": False, "error": LENT})
        kind = "days" if self.kind == "gap" and self.asked > 3 else self.kind
        return 200, subprocess.run([host(), kind, self.where, str(self.now), str(before)], check=True, capture_output=True, text=True).stdout


if __name__ == "__main__":
    host()
