#!/usr/bin/env python3
"""Mock of the timer's web API, for working on the page (web/) without a board.

Serves the page and fakes /api/state (with a simulated practice session:
pilots lapping, live signal, passes found like the firmware does), /api/cmd,
/api/timer, /api/hw, the settings POSTs and /update. With --gate it answers
as the base station does instead: the gate link and /api/station, no timer
settings. Standard library only:

    python3 -I firmware/webui-dev/mock_server.py [--port 8080] [--no-hw] [--gate] [--live]

Then open http://localhost:8080/. Pages in prototype/ open at /proto/<name>.html
against the same fake API. With --live the page reloads itself when
it changes on disk, for a preview beside the editor. To test the page's offline handling:

    curl -X POST 'http://localhost:8080/mock/offline?s=10'

a 5.8 GHz receiver fault (back with ?state=scanning):

    curl -X POST 'http://localhost:8080/mock/scan?state=RADIO%20FAULT'

the timer in safe mode after two failed starts (cmd=restart leaves it; ?on=stuck: the next restart never comes back):

    curl -X POST 'http://localhost:8080/mock/safe?on=1'

and the timer's power: source poe, usb or battery, the battery voltage, no
battery fitted, a full one not seen since power came on (battery null), or
the timer's chip temperature (charging held off below 25 C until 28 C, and
above 70 C until 65 C, as src/power_logic.h), or the charger slowing down:
The timer starts on PoE, charging:

    curl -X POST 'http://localhost:8080/mock/power?source=battery&mv=3450'
    curl -X POST 'http://localhost:8080/mock/power?battery=0'
    curl -X POST 'http://localhost:8080/mock/power?board=test'   # a timer that never has a battery, nor a GPS
    curl -X POST 'http://localhost:8080/mock/power?mv=4208&seen=0'
    curl -X POST 'http://localhost:8080/mock/power?temp=20'
    curl -X POST 'http://localhost:8080/mock/power?temp=75'
    curl -X POST 'http://localhost:8080/mock/power?throttled=1'
    curl -X POST 'http://localhost:8080/mock/power?faults=0x20'   # the charger's REG0C

the timer's log of its power modes, as the firmware's own code writes it (the
kinds are in mock_modes.py, which needs g++), and in the same way the laps
saved on it (mock_laps.py; none at first):

    curl -X POST 'http://localhost:8080/mock/modes?kind=gap'
    curl -X POST 'http://localhost:8080/mock/laps?kind=days'

and the timer's GPS (searching at first, a fix after a minute):

    curl -X POST 'http://localhost:8080/mock/gps?state=fix'      # or search, setup, silent

and, with --gate, the base station polling slowly (about every 2 s), the timer resting (?on=old: a timer
that does not say, and cannot be restarted from here) and passes it had to drop:

    curl -X POST 'http://localhost:8081/mock/idle?on=1'
    curl -X POST 'http://localhost:8081/mock/rest?on=1'           # until a command
    curl -X POST 'http://localhost:8081/mock/drop?n=3'
    curl -X POST 'http://localhost:8081/mock/link?up=0'           # the timer is out of reach (it goes on timing)
    curl -X POST 'http://localhost:8081/mock/link?up=0&modem=0'   # the base station's own radio stopped
    curl -X POST 'http://localhost:8081/mock/station?old=1'       # firmware too old to update itself
    curl -X POST 'http://localhost:8081/mock/station?fail=1'      # a new firmware does not start
    curl -X POST 'http://localhost:8081/mock/station?beside=0'    # older: takes none while the timer's update runs
    curl -X POST 'http://localhost:8081/mock/station?upload_s=20' # an upload takes 20 s, and nothing else is answered then
    curl -X POST 'http://localhost:8081/mock/station?restart=1'   # it restarted: 1 s of "reading the race", its passes numbered anew
    curl -X POST 'http://localhost:8081/mock/station?restart=1&reading=3000&null=1'   # for 3 s, with race: null as older ones answer
    curl -X POST 'http://localhost:8081/mock/station?restart=1&older_s=5'   # it has the newest four passes, and the older ones after 5 s
    curl -X POST 'http://localhost:8081/mock/station?version=0.1.0-alpha.4%2Bgate&id=...'   # runs that build
    curl -X POST 'http://localhost:8081/mock/station?held=0'      # keeps no question for the state until there is news, as older ones; held=4 back
    # after its own update, seconds until its modem answers, the timer is heard, the race is read and GitHub is in reach:
    curl -X POST 'http://localhost:8081/mock/station?modem_s=1.5&heard_s=4&race_s=5&github_s=6'

With --gate it also runs the timer's firmware update (mock_ota.py, which
says how to make one fail), and --published DIR stands in for GitHub.
And a LapRF client (LiveTime) connected, and running its race (0, 1 staged, 2 running). client=0&race=2: its
connection was lost during it (the timer keeps the race for 90 s):

    curl -X POST 'http://localhost:8080/mock/laprf?client=1&race=2'

and, with --gate, a command the timer never confirmed (start, stop, format, session,
slot, power, poweroff, saving, detect, calibrate or restart; none clears it), named in cmd.error
until one of its kind goes through. With next=1 the next one of its kind is lost on the
way instead: it is answered as sent and named a moment later. refuse= is the timer's
reason not to do it:

    curl -X POST 'http://localhost:8081/mock/lost?cmd=session'
    curl -X POST 'http://localhost:8081/mock/lost?cmd=slot&next=1'          # &timer=5D5D5D5D: at one beside the one in use
    curl -X POST 'http://localhost:8081/mock/lost?cmd=power&next=1&refuse=a%20value%20is%20out%20of%20range'
    curl -X POST 'http://localhost:8081/mock/waiting?what=the%20change%20of%20seat%203&sending=0'   # what the base station still tries; without what: nothing
    curl -X POST 'http://localhost:8081/mock/waiting?late=1'   # the one told as lost was carried out after all

a start whose race state comes before its start time and its round, ms ahead:

    curl -X POST 'http://localhost:8081/mock/late?ms=1500'

and a timer from before the race sessions (race: null, race_mode false; ?old=0 back):

    curl -X POST 'http://localhost:8081/mock/race?old=1'

passes at will, all of them at the same moment, ms ago:

    curl -X POST 'http://localhost:8080/mock/flood?seat=0,1,3&ago=200'

The timer keeps 512 passes and the base station 256, so a page opened late misses some.

The timer's race session (rounds, format, auto-start) follows src/race_logic.h,
in mock_race.py beside this file.

Pass detection (Settings > Detection: its three modes, the fly-through, a seat's own
settings) is in mock_detect.py; ?unsure= names the seats whose passes it cannot sort out,
?weak= those with a weak pass that may still count, and /mock/detect?old=1 answers as firmware without it does (no `detect` key), ?old=0 back:

    curl -X POST 'http://localhost:8080/mock/detect?unsure=0,3&weak=1'
    curl -X POST 'http://localhost:8080/mock/detect?old=1'
    curl -X POST 'http://localhost:8080/mock/detect?fly_ms=20000'   # give up a fly-through sooner than after 3 minutes

The search for a drone's channel is in mock_find.py. What transmits near the timer, two that are
nearly as strong, or nothing and a search of 5 s:

    curl -X POST 'http://localhost:8080/mock/find?mhz=5769'
    curl -X POST 'http://localhost:8080/mock/find?mhz=5769,5880'
    curl -X POST 'http://localhost:8080/mock/find?s=5'

People and settings (/api/kept, base station only) are in mock_kept.py:

    curl -X POST 'http://localhost:8081/mock/kept?wipe=1'       a new base station
    curl -X POST 'http://localhost:8081/mock/kept?restart=1'    power off and on, without what was not saved (?save=1)
    curl -X POST 'http://localhost:8081/mock/kept?old=1'        one without it, ?old=0 back; ?max=500, ?error=text, ?fail=1: it cannot hand it out, ?fail=damaged: it comes damaged

A course of several timers and its splits (/api/course and /api/splits, base station only) are in mock_course.py. A scene
is two, three or none; case is what becomes of the next lap: none, several, order, waiting, correct, gone, unsure (sooner than two timers can
tell apart) or quick (much faster than before):

    curl -X POST 'http://localhost:8081/mock/course?scene=three&case=waiting'
    curl -X POST 'http://localhost:8081/mock/course?deaf=1'   # hears only the lap timer
    curl -X POST 'http://localhost:8081/mock/course?follow=none'   # follows only the one in use, as before /api/timers; up: several; down, channel, room or gone: the second one of the course, or of those it holds, is not heard, and why; none: follows one
    curl -X POST 'http://localhost:8081/mock/timers?id=5D5D5D5D&bat_pct=12&low=1&snr=-12&loss=20'   # one that does not count: also up, source, battery, resting, charge, turning_off; an empty value is null. board=c5: its kind, also of the one that counts
    curl -X POST 'http://localhost:8081/mock/timers?bare=1'   # a base station that tells only which of them it hears
    curl -X POST 'http://localhost:8081/mock/timers?speed=fast'   # it talks faster while they are near; range: the way that reaches further; empty: it has only one now; none: it does not tell
    curl -X POST 'http://localhost:8081/mock/course?room=0'   # as after a start without memory for the course it keeps; 1: there is some again
    curl -X POST 'http://localhost:8081/mock/course?old=1'

Lap times in goggles (/api/goggles, base station only) are in mock_goggles.py, which only keeps
what it is told. An error of its radio, goggles that do not answer, a line that was sent, a pass that
no page has yet, a base station without the choice of what they show, and one without all of it:

    curl -X POST 'http://localhost:8081/mock/goggles?error=the+radio+did+not+start'
    curl -X POST 'http://localhost:8081/mock/goggles?silent=<pilot id>'
    curl -X POST 'http://localhost:8081/mock/goggles?pilot=<pilot id>&line=LAP+3++12.20&ago=8'
    curl -X POST 'http://localhost:8081/mock/goggles?counted=<ms>'
    curl -X POST 'http://localhost:8081/mock/goggles?plain=1'
    curl -X POST 'http://localhost:8081/mock/goggles?old=1'

Pairing (/api/pair) is in mock_pair.py, which lists the scenes. A new one of the base station's, how the next step
fails, and how long the row stands:

    curl -X POST 'http://localhost:8081/mock/pair?scene=many'
    curl -X POST 'http://localhost:8081/mock/pair?fail=exchanging&why=the+timer+does+not+answer'   # or adding, joining, stopping, forgetting
    curl -X POST 'http://localhost:8081/mock/pair?row_s=5'
    curl -X POST 'http://localhost:8081/mock/pair?old_row=1'   # firmware that does not say how long the row has been shown
    curl -X POST 'http://localhost:8081/mock/pair?restart=1'
    curl -X POST 'http://localhost:8081/mock/pair?older=1'     # a timer from before pairing near by, told after a search
    curl -X POST 'http://localhost:8081/mock/pair?hear_s=30'   # how long another timer is not heard once it is chosen
    curl -X POST 'http://localhost:8081/mock/pair?no_id=1'     # /api/state does not say which timer it is of, as before several timers
    curl -X POST 'http://localhost:8080/mock/pass?seat=0&ms=90000,100000'   # or ?forget=1: the timer no longer has any; &doubt=1: it is not sure of them
    curl -X POST 'http://localhost:8081/mock/pair?same_boot=1' # the next timer's start has the same number as this one's
    curl -X POST 'http://localhost:8081/mock/pair?empty=1'     # nobody flies at the next timer, from its first moment
    curl -X POST 'http://localhost:8081/mock/pair?aside_s=20'  # how long the timer in use waits for it (do=aside)
    curl -X POST 'http://localhost:8081/mock/pair?picture=0'   # the timer's picture cannot be loaded
    curl -X POST 'http://localhost:8081/mock/pair?friend=alone'   # Kalle's timer can be used (&flew_s=60, &used=1 by somebody else); or own, round, update, old. While it is used here: taken, other, restart or silent, and it is gone
    curl -X POST 'http://localhost:8081/mock/pair?seats=7'     # which seats of it are Kalle's, a bit each; seats= : not told yet
    curl -X POST 'http://localhost:8081/mock/pair?guest=Alex&round=1'   # Alex uses the timer in use, and has a round; &off=5658,5695: channels not counted; guest= : no more
    curl -X POST 'http://localhost:8081/mock/pair?start=old'   # why Start cannot be pressed; 1: it can

and the timer's own: somebody's dongle that asks it for a row, then adds it or not; whose it is, and the friend who uses it:

    curl -X POST 'http://localhost:8080/mock/pair?by=Kalle'
    curl -X POST 'http://localhost:8080/mock/pair?add=1'
    curl -X POST 'http://localhost:8080/mock/pair?owner=Kalle&guest=Alex'

The simulator (/api/sim) is in mock_sim.py. What the handset does (following, nothing, unmatched, lost, other_rate,
no_receiver, no_radio), the controller taken away so that the next start takes the dongle's restart, why it is refused
after that restart, a receiver board that is too old, and firmware without it:

    curl -X POST 'http://localhost:8081/mock/sim?scene=nothing'
    curl -X POST 'http://localhost:8081/mock/sim?controller=0'
    curl -X POST 'http://localhost:8081/mock/sim?controller=0&trouble=a+race+is+running'
    curl -X POST 'http://localhost:8081/mock/sim?board=6'
    curl -X POST 'http://localhost:8081/mock/sim?old=1'

/mock/clock?gps=0 is a board without a GPS: the page gives it the time of day (/api/time). &off=100
is one that already has another device's time, 100 s ahead:

    curl -X POST 'http://localhost:8081/mock/clock?gps=0&off=100'

/mock/signal holds a seat's signal up for a while, as a drone turned on beside the timer:

    curl -X POST 'http://localhost:8080/mock/signal?seat=0&level=3600&s=8'

Who flies near the timer, on any channel (firmware that listens; without /mock/air it is an older one). fly and land
take a frequency, guest=5806 is a pilot who comes and goes there, gone= how many seconds a silent one stays on the
list, lap= the seconds of a lap, and empty=1 takes all but the first channel off, as on a new timer. --air starts so, with two who fly and a guest:

    curl -X POST 'http://localhost:8080/mock/air?empty=1&fly=5732'
    curl -X POST 'http://localhost:8080/mock/air?land=5732&gone=10'

The API shapes follow the page's header comment, src/webui.cpp, src/eth.cpp
and basestation/common/base_api.cpp; when those change, change this file too.
"""
import argparse
import json
import math
import os
import random
import re
import subprocess
import threading
import time
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import sys
from urllib.parse import parse_qs, urlparse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # run with -I too
import mock_air  # noqa: E402
import mock_ota  # noqa: E402
from mock_ota import ota_package  # noqa: E402
from mock_race import Session  # noqa: E402
import mock_detect  # noqa: E402
import mock_find  # noqa: E402
import mock_host  # noqa: E402
import mock_laps  # noqa: E402
import mock_modes  # noqa: E402
from mock_course import CASES, Course  # noqa: E402
from mock_detect import Detect  # noqa: E402
from mock_find import Finder  # noqa: E402
from mock_goggles import Goggles  # noqa: E402
from mock_kept import Kept  # noqa: E402
import mock_pair  # noqa: E402
import mock_sim  # noqa: E402
import page_files  # noqa: E402 (firmware/tools, as ota_package)
import page_join  # noqa: E402

# How a base station names a command the timer never confirmed (base_api.cpp pageCommand); a seat change by its seat.
LOST = {"start": "the race start", "stop": "the race stop", "format": "the race format", "session": "forgetting the rounds",
        "slot": "the change of seat 1", "power": "the power settings", "poweroff": "turning off", "saving": "the power saving settings",
        "detect": "the pass detection settings", "calibrate": "the calibration step", "restart": "the restart", "find": "the search for a channel"}
PAGE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "web", "index.html")
VOICE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "voice-pack", "voice_en")
LOOKS = os.path.join(os.path.dirname(PAGE), "timer")   # what the page loads when it needs it (firmware/tools/page_files.py)
PROTO = os.path.join(os.path.dirname(os.path.abspath(__file__)), "prototype")   # throwaway design studies
MAX_CLIP_BYTES = 16384
PACK_LIMITS = {"/voice/pack.mp3": 212992, "/voice/pack.json": None}
SEATS = 8
SCAN_MS = 20          # simulation step
MIN_LAP_MS = 3000
# --live: the page asks for the file's version and reloads when it changes.
LIVE_RELOAD = b"""<script>{let v=null;setInterval(async()=>{try{const t=await (await fetch("/mock/page-version",{cache:"no-store"})).text();
if(v!==null&&t!==v)location.reload();v=t}catch(e){}},700)}</script>
"""
# What a Board has of the base station: the rest is the timer's, and each timer has its own.
STATIONS = ("lock", "no_start", "clips", "pack", "hw", "gate", "held_asks", "held_most", "asked", "pair", "others", "runs", "offline_until", "quiet_until", "goggles", "old_goggles", "kept", "course", "sim", "idle", "old_detect", "dropped", "address", "address_why", "address_old", "address_lost")
BOOT_S = 227          # the board has been up this long when the mock starts


OWNERS, ONLY_OWNER = ("power", "saving", "detect", "calibrate", "restart", "poweroff"), "only its owner may"   # what a friend cannot do with a timer


def address(n):
    """The dongle's address with that number."""
    return {"number": n, "address": "192.168.7.1" if n == 1 else f"192.168.{70 + n}.1", "name": "laptimer.local" if n == 1 else f"laptimer-{n}.local"}


def lost_text(what, why, seat=""):
    name = f"the change of seat {int(seat) + 1}" if what == "slot" and seat.isdigit() else LOST[what]
    return f"the timer refused {name}: {why}" if why else f"the timer did not confirm {name}"


def clock_time(text):
    """A time on the timer's clock, as race_json.cpp clockTime."""
    return text.isascii() and text.isdigit() and len(text) <= 10 and int(text) < 1 << 32


class Pilot:
    def __init__(self, rng, lap_s, floor, peak):
        self.rng = rng
        self.lap_s = lap_s
        self.floor = floor
        self.peak = peak
        self.next_gate = rng.uniform(1, lap_s)

    def rssi(self, t):
        """Signal at board time t (s): a floor with noise and a bump at the gate."""
        if t > self.next_gate + 2:
            self.next_gate += self.lap_s * self.rng.uniform(0.85, 1.2)
            self.height = self.peak * self.rng.uniform(0.8, 1.1)
        d = t - self.next_gate
        bump = getattr(self, "height", self.peak) * math.exp(-(d / 0.35) ** 2)
        return int(max(0, min(4096, self.floor + bump + self.rng.gauss(0, 45))))


class Quiet:
    """A channel nobody flies on."""
    def rssi(self, t):
        return 540


QUIET = Quiet()


class Board:
    def __init__(self, seed, hw, gate=False):
        self.rng = random.Random(seed)
        self.lock = threading.Lock()
        self.clips = {}
        self.pack = {}
        self.hw = hw and not gate
        self.gate = gate
        self.polls = 0
        self.held_asks, self.held_most, self.asked = 0, 4, 0   # questions for the state that wait for news (held_answers.h), and all there were
        self.scan_state = "scanning"
        # The timer's charger and battery (src/power.cpp), kept across restarts.
        self.source = "poe"
        self.battery = True
        self.bat_mv = 3860.0
        self.seen = True   # a battery seen fitted since the timer last lost power
        self.temp_c, self.cold, self.hot = 50.0, False, False   # the chip, warmer than the room
        self.throttled = False  # /mock/power?throttled=1: the charger slows down, its chip is hot
        self.power_at = time.monotonic()
        self.psettings = {"charge": True, "max_ma": 1024, "full_mv": 4208}
        self.saving = {"rest": True, "rest_min": 15, "looks_per_s": 4, "eth_off": True, "gps_sleep": True}
        self.off_at = None   # when a power-off goes dark
        self.faults = 0         # /mock/power?faults=0x20: the charger's REG0C
        self.idle = False       # /mock/idle: the base station polls about every 2 s
        self.gps_state = None   # /mock/gps: fix, search, setup or silent; None: a fix after a minute
        self.gps_t0 = time.monotonic()
        self.stuck = False      # /mock/safe?on=stuck: the next cmd=restart never comes back
        self.no_start = None    # /mock/pair?start=old: why Start cannot be pressed
        self.others = {}        # the timers that it has followed, by id: what is their own (own)
        self.boot()

    def save_laps(self, kind):
        if hasattr(self, "laps"):
            self.laps.close()
        self.laps = mock_laps.Laps(kind, self.gate, self.run)

    def restart_timer(self):
        if self.gate:   # the base station goes on, with the passes it has and their numbers; the timer is away, then new
            self.link_back = time.monotonic() + 6
            own = {k: getattr(self, k) for k in ("base_run", "dropped", "station_fw", "link_back", "passes", "next_no", "first_no")}
            self.boot()
            vars(self).update(own, before_no=own["next_no"] - 1)
            self.reading = (self.link_back + 1, False)
            self.t0, self.sim_ms = time.monotonic(), 0
            return
        self.boot()
        self.passes.clear()
        self.t0 = time.monotonic()   # uptime starts again
        self.sim_ms = 0
        self.offline_until = time.monotonic() + 6

    def own(self):
        """What is the timer's own, and its link's: all but the base station's."""
        return {k: v for k, v in vars(self).items() if k not in STATIONS and not k.startswith("station_")}

    def swap(self, id, leaves):
        """To another timer that it has followed: each goes on by itself. False: it knows of none."""
        self.others[leaves] = self.own()
        there = self.others.pop(id, None)
        if there:
            vars(self).update(there)
        return bool(there)

    def other_timer(self, same, leaves=None):
        """The base station follows another timer, heard in 2 s (/mock/pair?hear_s=), with a start and passes of its own.
        same: it is the same one. leaves: the one that it leaves."""
        if same:
            self.base_run, self.quiet_until = self.base_run + 1, time.monotonic() + self.pair.hear_s
            return
        if not leaves or not self.swap(self.pair.use, leaves):
            self.meet(leaves)
        self.quiet_until = time.monotonic() + self.pair.hear_s

    def meet(self, leaves):
        """A timer that it has not followed yet. leaves: the one before stays as it is, with its laps."""
        own = {k: v for k, v in vars(self).items() if k in ("pair", "others", "dropped", "offline_until") or k.startswith("station_")}   # the base station's
        self.runs = getattr(self, "runs", self.base_run) + 1
        kind, run = self.laps.kind, self.run
        if leaves:
            del self.laps   # it stays with the one that it leaves
        self.boot()
        vars(self).update(own, base_run=self.runs)
        if self.pair.same_boot:
            self.run = run
        self.save_laps(kind)
        self.passes = []
        if self.pair.empty:
            self.set_air({"empty": ["1"]})

    def follows(self, id):
        """Whether timer=<id> can be answered: for the one in use, and those it holds and follows beside it."""
        use = self.pair.use
        if id == use:
            return True
        if not self.course.follow or not any(t["id"] == id and not t["guest"] for t in self.pair.timers):
            return False
        if id not in self.others:
            self.others[use] = self.own()
            self.meet(use)
            self.others[id] = self.own()
            vars(self).update(self.others.pop(use))
        return True

    def start_now(self):
        """/api/timers: (start, start_why) of the one in use."""
        return self.no_start or ((False, "round") if self.session.state != "idle" else (False, "link") if self.gate and self.pair.radio() and not self.still_up() else (True, None))

    def theirs(self, id=None):
        """That timer, or the one in use, is a friend's."""
        t = self.pair.held(id or self.pair.use) if self.gate else None
        return bool(t) and not t["mine"]

    def lent(self, id=None):
        """That timer, or the one in use, is one's own and a friend uses it: it takes nothing from here."""
        t = self.pair.held(id or self.pair.use)
        return bool(t and t["guest"])

    def heard(self, id):
        """Whether one beside the one in use is heard (/mock/timers?id=&up=0)."""
        return self.course.beside.get(id, {}).get("up", True)

    def boot(self):
        self.safe = False
        self.searching = None  # gate, the radio is pairing: (since, the last answer heard, the last pass there)
        self.quiet_until = 0.0   # gate: nothing heard of the timer it follows, until then
        self.t0 = time.monotonic() - BOOT_S
        self.sim_ms = 0
        self.offline_until = 0.0
        self.address, self.address_why, self.address_old, self.address_lost = 1, None, False, False   # /mock/address
        # The base station's own firmware; /mock/station?old=1: too old to update itself, ?fail=1: a new one does not start.
        self.station_fw = {"version": "0.1.0-alpha.3+gate", "id": "5ac1e0f2b7d94c38", "on_trial": False, "protocol": 1}
        self.station_old = False
        self.station_fail = False
        self.station_next = None   # (at, firmware): what the base station runs once it is back
        # It takes its own image while the timer checks and tries its new one; /mock/station?beside=0: an older one.
        self.station_beside, self.station_waits, self.station_refused = True, None, None
        self.station_upload_s = 0.0   # /mock/station?upload_s=N: an upload takes this long, and nothing else is answered
        self.run = self.rng.randrange(1, 65536)
        self.resting = False   # gate, /mock/rest: None: a timer that does not say
        self.dark = False      # gate: the timer has turned itself off
        self.modes = mock_modes.Modes(dongle=self.gate)
        self.save_laps(self.laps.kind if hasattr(self, "laps") else "empty")   # stored, as well
        self.link_back = 0.0   # gate: the timer is away, restarting, until then
        self.dropped = 0       # gate, /mock/drop
        self.unheard = None    # gate, /mock/link: (since, the last answer heard, whether the modem still sends)
        self.base_run = self.run   # the base station's own start: another one after it restarts
        self.session = Session()   # in the timer's RAM: gone after a restart
        self.laprf = {"client": False, "race": 0}
        self.goggles = getattr(self, "goggles", None) or Goggles()   # in the base station's flash
        self.kept = getattr(self, "kept", None) or Kept()            # there too
        self.course = getattr(self, "course", None) or Course()      # and there
        self.wall = {"gps": getattr(self, "wall", {"gps": True})["gps"], "off": None, "tz": None, "asked": []}   # the time of day, from the GPS or a page
        self.old_goggles = getattr(self, "old_goggles", False)
        self.pair = getattr(self, "pair", None) or (mock_pair.Dongle(self.other_timer) if self.gate else mock_pair.Timer())   # stored, as well
        if self.gate:
            self.pair.linked = lambda: not self.unheard and time.monotonic() >= self.quiet_until
            self.pair.heard = lambda id: self.pair.linked() if id == self.pair.use else self.heard(id)
        self.sim = getattr(self, "sim", None) or mock_sim.Sim()   # the base station's
        self.finder = Finder(self.gate)
        self.old_detect = getattr(self, "old_detect", False)   # /mock/detect?old=1: firmware without automatic detection
        # gate: the command that failed last, kept until one of its kind goes through, and how many did.
        self.cmd_lost, self.cmd_error, self.cmd_failed = None, None, 0
        self.cmd_late, self.cmd_waiting = 0, None   # {what, sending, since}
        self.lose = {}         # /mock/lost?next=1: command -> the timer's reason, or None for one never confirmed
        self.losing = []       # (at, command, text): given up at that time
        self.late_ms, self.late = 0, None   # /mock/late: how long, and (until, the old start, the old race)
        self.old_race = False
        self.reading = (0.0, False)         # a base station that restarted: until when it reads the race, and whether it says null
        self.first_no = 1      # gate: the pass its number 1 is
        self.older = None      # gate: (when the older passes are read, the first of them)
        self.name = "001"
        self.min_lap = MIN_LAP_MS
        freqs = [5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917]
        self.slots = [{"on": 0, "f": f, "t": 3200, "r": 0} for f in freqs]
        self.pilots = {}
        for i, (lap, floor, peak) in {0: (12.5, 1850, 1900), 1: (13.8, 2050, 1700),
                                      3: (15.2, 1950, 1500), 6: (11.6, 2200, 1650)}.items():
            self.slots[i]["on"] = 1
            self.pilots[i] = Pilot(self.rng, lap, floor, peak)
        self.slots[3]["t"] = 3300
        self.detect = Detect(SEATS)   # in the timer's flash, but a restart of the mock starts it again
        self.held = {}   # /mock/signal: seat -> (level, until sim_ms)
        self.air = None  # /mock/air
        self.crossing = [None] * SEATS   # (peak, peak_ms, since ms) while above the threshold
        self.last_pass = [0] * SEATS
        self.passes = []
        self.next_no = 1   # each pass is numbered here ("no"); the timer's own number ("id") is from 1 at each start of it
        self.before_no = 0   # the last one before this start
        self.leds = {"brightness": 60, "idle": "#203040", "flashMs": 400, "beep": True,
                     "pilot": ["#ff3b30", "#34c759", "#0a84ff", "#ffcc00", "#af52de", "#ff9500", "#5ac8fa", "#f2f2f2"]}
        # Run the simulation a while, so the page starts with passes.
        self.advance(BOOT_S * 1000 - 90_000, quiet=True)

    def now_ms(self):
        return int((time.monotonic() - self.t0) * 1000)

    def advance(self, to_ms=None, quiet=False):
        to_ms = self.now_ms() if to_ms is None else to_ms
        if quiet:
            self.sim_ms = to_ms
            return
        # Nobody has asked for a while: what was flown before the last minute and a half is left out, as when it starts. To
        # work out all of it takes longer than a page waits for an answer: 5 s after 18 minutes, and more on a slow computer.
        if to_ms - self.sim_ms > 120_000:
            self.sim_ms, self.crossing = to_ms - 90_000, [None] * SEATS
        while self.sim_ms < to_ms:
            self.sim_ms += SCAN_MS
            t = self.sim_ms / 1000
            if self.air:
                self.air.step(self.sim_ms)
            for i, p in [(i, self.air.at(s["f"]) or QUIET) for i, s in enumerate(self.slots)] if self.air else self.pilots.items():
                s = self.slots[i]
                r = p.rssi(t)
                level, until = self.held.get(i, (0, 0))
                if self.sim_ms < until:
                    r = max(r, level)
                if not s["on"] or self.resting:
                    continue
                s["r"] = r
                d = self.detect
                d.sample(i, r, self.sim_ms)
                enter, leave = d.span(i, s["t"])
                c = self.crossing[i]
                if c is None:
                    if r >= enter:
                        self.crossing[i] = (r, self.sim_ms, self.sim_ms)
                elif r > c[0]:
                    self.crossing[i] = (r, self.sim_ms, c[2])
                elif r < leave:
                    self.crossing[i] = None
                    self.pass_(i, c[1], c[0], self.sim_ms - c[2])
            if self.sim_ms % 100 == 0:
                self.session.step(self.sim_ms, self.rng.randrange(1 << 30), self.laprf["race"] != 0)

    def set_air(self, q):
        if not self.air:
            self.air = mock_air.Air(lambda lap_s: Pilot(self.rng, lap_s, 1500, 1900))
        if "empty" in q:
            self.advance()
            self.passes.clear()   # it goes on counting: only a restart begins anew
            for i, s in enumerate(self.slots):
                s["on"] = int(i == 0)
        for mhz in q.get("land", []):
            self.air.land(int(mhz), self.sim_ms)
        for mhz in q.get("fly", []):
            self.air.fly(int(mhz), self.sim_ms, float(q.get("lap", ["9"])[0]))
        if "guest" in q:
            self.air.guest = (int(q["guest"][0]), self.sim_ms)
        if "gone" in q:
            self.air.gone_ms = int(1000 * float(q["gone"][0]))

    def pass_(self, i, at, peak, long_ms):
        last = self.last_pass[i]
        if last and at - last < self.min_lap:
            return
        self.last_pass[i] = at
        for at, peak in self.detect.found(i, at, peak, long_ms):   # auto hands the first one over late
            self.report(i, at, peak)

    def report(self, i, at, peak):
        self.add_pass(i, at, peak)
        self.passes = self.passes[-256 if self.gate else -512:]
        self.session.pass_(i, at)

    def add_pass(self, seat, ms, peak, **more):
        self.passes.append({"no": self.next_no, "boot": self.run, "id": self.next_no - self.before_no, "seat": seat, "ms": ms, "peak": peak, **more})
        self.next_no += 1

    def time_of_day(self):
        gps = self.gps()["fix"] and self.wall["gps"]
        utc = int(time.time() * 1000) if gps else self.wall["off"] and self.now_ms() + self.wall["off"]
        return {"utc": utc, "utc_from": "gps" if gps else "page" if utc else None}

    def time_api(self, f=None):
        """GET and POST /api/time (src/wall_time.h), in outline: (status, answer)."""
        w, t = self.wall, self.time_of_day()
        run = self.base_run if self.gate else self.run
        if f is not None:
            w["asked"].append(dict(f))
            if "tz" not in f:
                return 400, {"ok": False, "error": "tz must be -840 to 840 minutes"}
            if "utc" in f:
                if int(f["run"]) != run:
                    return 400, {"ok": False, "error": "it has restarted since it was asked"}
                off = int(f["utc"]) - int(f["now"])
                wrong = off + self.now_ms() - t["utc"] if t["utc"] else 0
                if abs(wrong) > 2000 and (t["utc_from"] == "gps" or f.get("force") != "1"):
                    return 409, {"ok": False, "refused": True, "off_ms": wrong, "error": f"this device's clock is {abs(wrong) // 1000} s "
                                 + ("behind" if wrong < 0 else "ahead of") + (" the GPS time" if t["utc_from"] == "gps" else " another device's")}
                if t["utc_from"] != "gps":
                    w["off"] = off
            w["tz"] = int(f["tz"])
        t = self.time_of_day()
        return 200, {**({} if f is None else {"ok": True}), "run": run, "now": self.now_ms(), "utc": t["utc"], "from": t["utc_from"],
                     "error_ms": 200 if t["utc"] else None, "tz": w["tz"], "mock": w["asked"][-20:]}

    def restart_station(self, reading_ms=1000, null=False, older_s=0):
        """The base station starts again: it reads the race, and numbers the passes the timer keeps from 1. The newest
        come first; once the older ones are read all are numbered anew."""
        self.base_run += 1
        if self.gate and self.pair.aside:
            self.pair.back()
        self.reading = (time.monotonic() + reading_ms / 1000, null)
        self.first_no = self.passes[0]["no"] if self.passes else self.next_no
        self.older = None
        if older_s and len(self.passes) > 4:
            self.older, self.first_no = (time.monotonic() + older_s, self.first_no), self.passes[-4]["no"]
        self.cmd_lost, self.cmd_error, self.cmd_failed, self.losing = None, None, 0, []
        self.cmd_late, self.cmd_waiting = 0, None

    def lost(self, what, text):
        self.cmd_lost, self.cmd_error = what, text
        self.cmd_failed += 1

    def news(self):
        """As the base station's newsNow(): another one when there is something a page should know at once."""
        s = self.session
        return zlib.crc32(repr((self.base_run, self.run, self.next_no, self.first_no, self.older is None, s.timer_race(), s.json(), self.slots and [(x["on"], x["f"], x["t"]) for x in self.slots],
                                len(self.losing), self.cmd_failed, self.cmd_late, self.cmd_error, self.resting, self.scan_state, self.laprf, self.dark, self.offline(), self.sim.on, self.kept.tag(), self.course.timers and self.course.tag())).encode())

    def offline(self):
        return time.monotonic() < self.offline_until

    def gps(self):
        """Include a Stockholm position only while the receiver has a fix."""
        state = self.gps_state or ("fix" if time.monotonic() - self.gps_t0 > 60 else "search")
        if state == "none":   # no GPS on the board
            return {"fix": False, "sats": None, "in_view": None, "receiver": None}
        if state == "silent":
            return {"fix": False, "sats": None, "in_view": None, "receiver": "silent"}
        if self.resting and self.saving["gps_sleep"]:   # it sleeps with the timer
            return {"fix": False, "sats": None, "in_view": None, "receiver": None}
        fix = state == "fix"
        return {"fix": fix, "sats": 9 if fix else 0, "in_view": 12 if fix else 7, "receiver": "setup" if state == "setup" else "ok",
                **({"lat": 59.33, "lon": 18.07} if fix else {})}

    def power(self):
        """timer.power, as hw::formatPower writes it; over the gate link without the rails."""
        t = time.monotonic()
        dt, self.power_at = t - self.power_at, t
        if self.off_at is not None and t >= self.off_at:   # dark until outside power comes back
            if self.gate:   # the base station goes on, with what it heard last
                self.dark = True
            else:
                self.off_at, self.offline_until = None, float("inf")
        ps, outside = self.psettings, self.source != "battery"
        charge, charge_ma = "none", 0
        self.cold = self.temp_c < 25 or (self.cold and self.temp_c < 28)
        self.hot = self.temp_c > 70 or (self.hot and self.temp_c > 65)
        if self.battery and outside and ps["charge"] and not self.cold and not self.hot:
            if self.bat_mv >= ps["full_mv"] - 8:
                charge = "done"
            else:
                charge = "pre" if self.bat_mv < 3000 else "fast"
                charge_ma = ps["max_ma"] if charge == "fast" else 128
                self.bat_mv = min(ps["full_mv"], self.bat_mv + dt * charge_ma / 1024 * 2.0)
        elif self.battery and not outside:
            self.bat_mv = max(3300.0, self.bat_mv - dt * 1.5)
        # On outside power a full battery reads the same as none, unless one was seen since power came on.
        unsure = self.battery and outside and self.bat_mv >= ps["full_mv"] - 8 and charge_ma == 0
        if self.battery and (not unsure or charge_ma >= 100 or not outside):
            self.seen = True
        present = self.battery and (self.seen or not unsure)
        mv = round(self.bat_mv) if present else None
        if mv is not None and self.gate:
            mv = mv // 20 * 20
        out = {"poe_mv": 46100 + self.rng.randint(-80, 80) if self.source == "poe" else 0,
               "vbus_mv": 5200 if self.source == "usb" else 0, "sys_mv": round(self.bat_mv) if not outside else 3700,
               "battery": True if present else False if not self.battery else None, "bat_mv": mv, "bat_pct": None if mv is None else max(0, min(100, round((mv - 3300) / 9))),
               "charge": charge, "charge_ma": charge_ma, "source": self.source, "faults": self.faults,
               "low": not outside and self.bat_mv < 3500, "turning_off": self.off_at is not None,
               "temp_c": round(self.temp_c + self.rng.uniform(-0.2, 0.2), 1), "cold": self.cold, "hot": self.hot, "throttled": self.throttled, "ts_pct": None,
               "settings": dict(ps)}
        if self.gate:
            out.update(poe_mv=None, vbus_mv=None, sys_mv=None)
        return out

    def follow_course(self):
        if self.gate:
            self.course.step(self.now_ms(), self.base_run, self.run, self.passes, self.slots, self.session.rounds, self.goggles.min_lap, self.goggles.max_lap,
                             2.5 if self.detect.mode == "auto" else 4 if self.detect.mode == "manual" and self.detect.drop >= 640 else None)

    def state(self, since):
        self.advance()
        for x in [x for x in self.losing if time.monotonic() >= x[0]]:
            self.losing.remove(x)
            self.lost(*x[1:])
        if self.older and time.monotonic() >= self.older[0]:
            self.first_no, self.older, self.base_run = self.older[1], None, self.base_run + 1
        now = self.now_ms()
        self.polls += 5
        self.follow_course()
        seats = sum(1 << i for i, s in enumerate(self.slots) if s["on"])
        out = {"via": "gate" if self.gate else "timer", **({"timer_id": self.pair.use} if self.gate and not self.pair.no_id else {}), "run": self.base_run, "link": None,
               "timer": {"boot": self.run, "race": self.session.timer_race(), "now": now,
                         "start": self.session.rounds[-1]["start"] if self.session.rounds else 0, "seats": seats,
                         **self.time_of_day(), "laprf": dict(self.laprf),
                         "levels": [s["r"] if s["on"] else 0 for s in self.slots], "power": self.power(), "gps": self.gps(), "saving": dict(self.saving)},
               "race": None if self.old_race else self.session.json(),
               "slots": [{"on": bool(s["on"]), "mhz": s["f"], "t": s["t"]} for s in self.slots],
               "cmd": {"pending": len(self.losing), "failed": self.cmd_failed, "late": self.cmd_late, "error": self.cmd_error,
                       "waiting": self.cmd_waiting and {"what": self.cmd_waiting["what"], "sending": self.cmd_waiting["sending"],
                                                        "ms": int(1000 * (time.monotonic() - self.cmd_waiting["since"]))}}}
        out["air"] = self.air.json(self.sim_ms) if self.air else None
        if not self.old_detect:   # older firmware leaves `detect` out
            out["detect"] = self.detect.json(self.slots)
            out["find"] = self.finder.json()
        if self.gate:
            rssi = -62 + self.rng.randint(-2, 2)
            out["link"] = {"up": True, "sent": self.polls, "lost_passes": self.dropped, "idle": self.idle, "age": self.rng.randint(20, 2300 if self.idle else 180), "rssi": rssi, "snr": 9,
                           "loss": self.rng.choice((0, 0, 0, 1)), "rtt_ms": 36, "polls": self.polls,
                           "replies": self.polls - self.polls // 300,
                           "to_timer": {"loss": self.rng.choice((0, 0, 4, 9)), "rssi": rssi - 8, "snr": 3.5},
                           "from_timer": {"loss": self.rng.choice((0, 0, 1)), "rssi": rssi, "snr": 9,
                                          "noise": -105 + self.rng.randint(-1, 1), "noise_peak": -98 + self.rng.randint(-2, 2)},
                           "sf": 10, "bw_khz": 406, "snr_floor": -15.0, "poll_ms": 2220 if self.idle else self.rng.randint(200, 350),
                           "modem": "c5-gate-modem 5 radio 0, 2482000 kHz, SF10 406 kHz wide, -8 dBm"}
            out["race_mode"] = not self.old_race
            out["older_coming"] = self.older is not None
            out["timer"]["receiver_stopped"] = seats != 0 and self.scan_state != "scanning"
            out["timer"]["resting"] = self.resting
            if self.late and time.monotonic() < self.late[0] and out["timer"]["race"] == 1:
                out["timer"]["start"], out["race"] = self.late[1:]
            if time.monotonic() < self.reading[0]:   # only with ?null=1: else the answer is a 503
                out["race"] = None
                del out["race_mode"]
        else:
            out["scan"] = self.scan_state
            out["scanning"] = self.scan_state == "scanning" and not self.safe
            out["safe_mode"] = self.safe
            if self.safe:
                out["timer"].update(seats=None, levels=None, gps={"fix": False, "sats": None, "in_view": None, "receiver": None})
                out["slots"] = out["detect"] = None
        off = self.first_no - 1
        sent = [{**{k: v for k, v in p.items() if k != "no"}, "n": p["no"] - off} for p in self.passes if p["no"] - off > max(since, 0)][:64 if self.gate else 32]
        out["passes"] = sent
        out["next"] = sent[-1]["n"] if sent else min(since, self.next_no - 1 - off)
        return out

    def timer_settings(self):
        return {"name": self.name, "min_lap_ms": self.min_lap, "leds": self.leds}

    def station(self):
        out = {"sim": self.sim.on}
        if self.station_next and time.monotonic() >= self.station_next[0]:
            self.station_fw, self.station_next = self.station_next[1], None
        if not self.station_old:
            out["firmware"] = dict(self.station_fw)
            if self.station_beside:
                out["firmware"].update(beside=True, waits=self.station_waits is not None, refused=self.station_refused)
            out["package_room"] = ota_package.PACKAGE_ROOM
        return out

    def station_flash(self, data, wait=False):
        """POST /api/station/firmware: what the base station checks, then its restart, or (wait) that once the timer
        has kept its new image (station_tick); None or why not."""
        try:
            parts = ota_package.parse(data)
            image = ota_package.whole_image(data)
        except ota_package.Error as e:
            return str(e)
        if image[12] | image[13] << 8 != 0x0009:
            return "firmware for another board (the timer's?)"
        new = {"version": parts[0][5].decode(), "id": parts[0][3].hex(), "on_trial": True,
               "protocol": self.station_fw.get("protocol", 1)}
        self.station_waits, self.station_refused = new, None
        if not wait:
            self.station_restart()
        return None

    def station_restart(self):
        new, self.station_waits = self.station_waits, None
        self.offline_until = time.monotonic() + 1 + 6
        self.station_next = (self.offline_until, dict(self.station_fw) if self.station_fail else new)
        self.restart_station()

    def station_tick(self, ota):
        """An image that waits: the restart into it a second after the timer kept its own, or it is dropped."""
        ota.advance()
        self.pair.ota = ota
        self.pair.tick(ota)
        if not self.station_waits or ota.step not in ("done", "failed"):
            return
        why = ("the timer did not keep its new firmware" if ota.step == "failed"
               else "LiveTime runs a race" if self.laprf["race"]
               else "a race is running" if self.session.state != "idle" else None)
        if why:
            self.station_waits, self.station_refused = None, why
        elif time.monotonic() >= ota.step_start + mock_ota.SECONDS["confirm"] + 1:
            self.station_restart()
            ota.restarted(self.offline_until)

    def not_heard(self, modem):
        """The base station's state from its start until it hears the timer, or from a change of timer: it goes on counting its polls."""
        out = self.state(0)
        link = {k: None for k in out["link"]}
        asked = self.polls if time.monotonic() < self.quiet_until else 0
        link.update(up=False, sent=asked, polls=asked, replies=0, loss=0, lost_passes=0, idle=False, sf=10, bw_khz=406,
                    snr_floor=-15.0, poll_ms=200, modem=out["link"]["modem"] if modem else "",
                    to_timer={"loss": None, "rssi": None, "snr": None},
                    from_timer={"loss": None, "rssi": None, "snr": None, "noise": None, "noise_peak": None})
        if self.lent():   # heard until the friend took it
            was = out["link"]
            link.update({k: was[k] for k in ("rssi", "snr", "rtt_ms")}, age=12000, from_timer=was["from_timer"] | {"loss": None})
        return {"via": "gate", "timer_id": self.pair.use, "run": self.base_run, "link": link, "older_coming": False, "timer": None, "slots": None, "detect": None,
                "find": None, "air": None, "race": None, "race_mode": None, "cmd": out["cmd"], "passes": [], "next": 0}

    def still_up(self):
        """While the radio is used for pairing: the timer that was heard until then does not count as lost yet."""
        return bool(self.searching) and time.monotonic() - self.searching[0] < (10 if self.searching[1]["link"]["idle"] else 2)

    def last_heard(self, since):
        """The base station's state while its radio is used for pairing: what it heard last of the timer, which soon counts as lost."""
        at, was, last = self.searching
        gone, out = time.monotonic() - at, self.state(since)
        passes = [p for p in out["passes"] if p["n"] <= last]
        return {**out, **{k: was[k] for k in ("timer", "slots", "detect", "find", "air", "race", "race_mode") if k in was}, "passes": passes,
                "next": passes[-1]["n"] if passes else min(since, last),
                "link": {**was["link"], "up": self.still_up(), "age": was["link"]["age"] + int(1000 * gone)}}

    def hw_report(self):
        up = self.now_ms() // 1000
        out = {
            "power": self.power(),
            "saving": dict(self.saving),
            "gps": {"fix": False, "sats": 0, "in_view": 7,
                    "in_view_by": {"gps": 4, "gal": 2, "bds": 1, "qzss": 0, "glo": None}, "utc": None, "pps": 0,
                    "pps_age_ms": None, "ppm": None, "nmea_age_ms": self.rng.randint(20, 900), "bad_sentences": 0,
                    "baud": 38400, "setup": "ok"},
            "lora": {"present": True, "state": "rx", "freq_mhz": 2482, "noise_dbm": round(-105.5 + self.rng.uniform(-1, 1), 1),
                     "rx_packets": 0, "bad_packets": 0, "last_rssi_dbm": None, "last_snr_db": None, "gate_polls": 0, "tx_enabled": True, "error": None},
            "eth": {"speed": 100, "ip": "192.168.1.244", "name": self.name, "direct": False, "link_drops": 0},
            "sys": {"up_s": up, "heap": 28340 + self.rng.randint(-600, 600), "heap_min": 19664, "heap_dma_largest": 21504,
                    "fw": "1.2.3-laprf.eth.2", "built": "Dec 19 2026 20:11:55", "image": "9f3a61c0", "slot": "ota_1", "reset": "restart",
                    "scan_per_s": 1000},
        }
        if self.safe:   # GPS, LoRa and the scan were never started
            out["gps"] = {"fix": False, "sats": None, "in_view": None, "in_view_by": dict.fromkeys(out["gps"]["in_view_by"]),
                          "utc": None, "pps": 0, "pps_age_ms": None, "ppm": None, "nmea_age_ms": None, "bad_sentences": 0,
                          "baud": 0, "setup": "pending"}
            out["lora"].update(present=False, state="off", freq_mhz=None, noise_dbm=None)
            out["sys"]["scan_per_s"] = None
        return out


def rgb(v):
    """The six digits of "#rrggbb", or of "%23rrggbb" as a form has it (webui.cpp)."""
    return v.removeprefix("#").removeprefix("%23").lower()


def colour(v):
    v = rgb(v)
    return len(v) == 6 and all(c in "0123456789abcdefABCDEF" for c in v)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    timeout = 30       # s without a byte: whoever was there is gone (a computer that went to sleep)
    board: Board = None
    live = False
    cloud = False
    ota = mock_ota.Ota()
    news = {}          # what an answer about the state tells of the next question
    published = None   # --published: a directory standing in for GitHub

    def log_message(self, fmt, *args):
        if not self.path.startswith("/api/state") and not self.path.startswith("/api/hw "):
            super().log_message(fmt, *args)

    def send(self, code, body, kind="application/json", extra=(), cache="no-store"):
        data = body if isinstance(body, bytes) else body.encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        if code != 304:
            self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", cache)
        if self.board.gate and not self.board.kept.old and self.path.startswith("/api/"):
            self.send_header("X-Kept", self.board.kept.tag())
        for k, v in self.news.items() if code == 200 else ():
            self.send_header(k, v)
        if self.board.gate and not self.board.course.old and self.board.course.timers and self.path.startswith("/api/"):
            self.send_header("X-Splits", self.board.course.tag())
        for k, v in extra:
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)

    def ok(self, good=True, problem=""):
        if good:
            self.send(200, '{"ok":true}')
        else:
            self.send(400, json.dumps({"ok": False, "error": problem}))

    def form(self):
        """As the devices read one (firmware/src/form.h): as it came. Only the base station's web server decodes, and only
        the content type curl sends, which the page does not."""
        text = self.body.decode(errors="replace")
        if self.board.gate and self.headers.get("Content-Type", "").startswith("application/x-www-form-urlencoded"):
            return {k: v[0] for k, v in parse_qs(text, keep_blank_values=True).items()}
        return dict(x.split("=", 1) for x in text.split("&") if "=" in x)

    def none(self):
        """No such address: the timer's server says so in words, the base station's in JSON."""
        if self.board.gate and self.path.startswith("/api/"):
            return self.send(404, '{"ok":false,"error":"no such API"}')
        self.send(404, "Nothing matches the given URI", "text/plain")

    def sim_busy(self):
        self.send(503, json.dumps({"ok": False, "sim": True, "error": mock_sim.BUSY}))

    def hold(self, asked):
        """The base station's serveState(): a page that knows all there is waits until there is news, wait= ms at the most."""
        b, end = self.board, time.monotonic() + min(int(asked["wait"][0]), 250) / 1000
        known = lambda: (b.advance(), b.follow_course(), b.news())[2]
        with b.lock:
            now = known()
            waits = str(now) == asked.get("news", [""])[0] and b.next_no - b.first_no <= int(asked.get("since", ["0"])[0])
            room = b.held_asks < b.held_most
            b.held_asks += waits and room
        if waits and room:
            was = now
            while now == was and time.monotonic() < end:
                time.sleep(.01)
                with b.lock:
                    now = known()
            with b.lock:
                b.held_asks -= 1
        self.news = {"X-News": str(now), **({} if waits and not room else {"X-Ask": "0"})}

    def stall(self):
        """Offline: no answer at all, as when the cable is out."""
        time.sleep(4)
        self.close_connection = True

    def audio_upload(self, limit):
        try:
            size = int(self.headers.get("Content-Length", "0"))
        except ValueError:
            size = 0
        if size <= 0:
            self.close_connection = True
            return self.ok(False, "Expected a non-empty upload")
        if limit and size > limit:
            self.close_connection = True
            return self.send(413, f"Maximum size is {limit} bytes", "text/plain")
        data = self.rfile.read(size)
        if len(data) != size:
            return self.ok(False, "Incomplete upload")
        return data

    def pilot_clip(self):
        match = re.fullmatch(r"/api/voice/pilot/([0-9])", urlparse(self.path).path)
        if not match or int(match[1]) >= SEATS:
            self.close_connection = True
            return self.send(404, "Unknown seat", "text/plain")
        seat = int(match[1])
        if self.board.gate and not self.board.kept.old and seat > 5:   # their place holds what /api/kept keeps
            self.close_connection = True
            return self.send(501, json.dumps({"ok": False, "error": "no room for recordings of the last two channels"}))
        if self.command == "PUT":
            data = self.audio_upload(MAX_CLIP_BYTES)
            if data is None:
                return
        with self.board.lock:
            clips = self.board.clips
            if self.command == "PUT":
                clips[seat] = data
            clip = clips.pop(seat, None) if self.command == "DELETE" else clips.get(seat)
        if clip is None:
            return self.send(404, "No clip", "text/plain")
        if self.command == "GET":
            return self.send(200, clip, "application/octet-stream")
        self.ok()

    do_DELETE = pilot_clip

    def do_PUT(self):
        path = urlparse(self.path).path
        if self.board.gate and path in PACK_LIMITS:
            data = self.audio_upload(PACK_LIMITS[path])
            if data is not None:
                with self.board.lock:
                    self.board.pack[path] = (f'"{time.time_ns():x}"', data)
                self.ok()
            return
        self.pilot_clip()

    def do_GET(self):
        b = self.board
        self.news = {}
        url = urlparse(self.path)
        path = url.path
        if b.gate:
            with b.lock:
                b.station_tick(self.ota)
        if b.gate and path.startswith("/api/") and b.sim.away() or b.station_next and b.offline():   # the base station restarts: nobody there
            self.close_connection = True
            return
        asked = {k: v[0] for k, v in parse_qs(url.query, keep_blank_values=True).items()}
        if b.gate and "timer" in asked and path in ("/api/laps", "/api/modes", "/api/ota", "/api/goggles", "/api/time") and asked["timer"] != b.pair.use:
            return self.other_timer("another timer is in use now")
        if path in PACK_LIMITS:
            ext = os.path.splitext(path)[1]
            with b.lock:
                saved = b.pack.get(path)
            if saved:
                tag, data = saved
            else:
                with open(VOICE + ext, "rb") as f:
                    stat = os.fstat(f.fileno())
                    tag, data = f'"{stat.st_mtime_ns:x}-{stat.st_size:x}"', f.read()
            tags = [t.strip().removeprefix("W/") for t in self.headers.get("If-None-Match", "").split(",")]
            cached = tag in tags or "*" in tags
            self.send(304 if cached else 200, b"" if cached else data,
                      "audio/mpeg" if ext == ".mp3" else "application/json",
                      [("ETag", tag)], cache="public, max-age=86400")
        elif path.startswith("/api/voice/pilot/"):
            self.pilot_clip()
        elif path == "/" or path.startswith("/proto/"):
            name = os.path.basename(path)
            file = PAGE if path == "/" else os.path.join(PROTO, name)
            if not name.endswith(".html") and path != "/" or not os.path.isfile(file):
                return self.send(404, "no such page\n", "text/plain; charset=utf-8")
            page = page_join.join(file).encode()
            if self.live:
                page = page.replace(b"</body>", LIVE_RELOAD + b"</body>", 1)
            if self.published:
                page = page.replace(b"https://raw.githubusercontent.com/liltaket/c5-laptimer/firmware-updates/",
                                    b"/mock/published/", 1)
            if self.cloud:
                page = page.replace(b'const LINK_BY = "https:"', b'const LINK_BY = "http:"', 1)
            self.send(200, page, "text/html; charset=utf-8")
        elif path.startswith("/mock/published/") and self.published:
            if not self.ota.back("github"):   # no way there yet: the connection breaks
                self.close_connection = True
                return
            file = os.path.realpath(os.path.join(self.published, path[len("/mock/published/"):]))
            if not file.startswith(os.path.realpath(self.published) + os.sep) or not os.path.isfile(file):
                return self.send(404, "404: Not Found", "text/plain")
            with open(file, "rb") as f:
                self.send(200, f.read(), "application/octet-stream", [("Access-Control-Allow-Origin", "*")])
        elif path.startswith("/timer/") and b.gate and b.pair.picture:
            try:
                kind, data = {p: (k, d) for p, k, d in page_files.page_files()}[path]
            except page_files.Error as e:
                print(e, file=sys.stderr)
                return self.send(404, "404: Not Found", "text/plain")
            except KeyError:
                return self.send(404, "404: Not Found", "text/plain")
            self.send(200, data, kind, cache="max-age=31536000, immutable")
        elif path == "/api/ota" and b.gate:
            with b.lock:
                self.send(200, json.dumps({**({"timer_id": b.pair.use} if b.gate else {}), **self.ota.state(), **({"timer": None, "link": False} if b.lent() else {})}))
        elif path == "/update" and b.gate:
            self.send(302, "", "text/plain", [("Location", "/#update")])
        elif path == "/mock/page-version" and self.live:
            files = page_join.parts(PAGE) + [os.path.join(LOOKS, f) for f in os.listdir(LOOKS)] + ([os.path.join(PROTO, f) for f in os.listdir(PROTO)] if os.path.isdir(PROTO) else [])
            self.send(200, str(max(os.stat(f).st_mtime_ns for f in files)), "text/plain; charset=utf-8")
        elif path == "/api/address" and b.gate and not b.address_old:
            self.send(200, json.dumps({**address(b.address), "restarting": False, "refused": b.address_why, "choices": [address(n) for n in range(1, 10)]}))
        elif path == "/api/sim" and b.gate and not b.sim.old:
            with b.lock:
                self.send(200, json.dumps(b.sim.json()))
        elif path == "/api/state":
            b.asked += 1
            asked = parse_qs(url.query)
            if b.gate and "wait" in asked and "timer" not in asked and b.held_most and not b.offline() and not b.sim.on:
                self.hold(asked)
            if b.offline():
                return self.stall()
            if b.sim.on:
                return self.sim_busy()
            of = parse_qs(url.query, keep_blank_values=True).get("timer", [b.pair.use])[0] if b.gate else None
            if b.gate and of != b.pair.use:   # one that is followed beside the one in use
                with b.lock:
                    if not b.follows(of):
                        return self.other_timer("no such timer is followed now")
                    use, since = b.pair.use, parse_qs(url.query).get("since", ["0"])[0]
                    b.swap(of, use)
                    try:
                        out = {**b.state(int(since) if since.isdigit() else 0), "timer_id": of}
                        out["link"]["up"] = b.heard(of)
                        return self.send(200, json.dumps(out))
                    finally:
                        b.swap(use, of)
            if b.gate and (b.pair.silent() or time.monotonic() < b.quiet_until):
                with b.lock:
                    b.pair.follow()
                    if b.searching and b.pair.radio():
                        since = parse_qs(url.query).get("since", ["0"])[0]
                        return self.send(200, json.dumps(b.last_heard(int(since) if since.isdigit() else 0)))
                    return self.send(200, json.dumps(b.not_heard(True)))
            if not self.ota.back("heard"):
                with b.lock:
                    return self.send(200, json.dumps(b.not_heard(self.ota.back("modem"))))
            since = parse_qs(url.query).get("since", ["0"])[0]
            if b.link_back <= time.monotonic() < b.reading[0] and not b.reading[1] or not self.ota.back("race"):
                return self.send(503, json.dumps({"ok": False, "error": "reading the race from the timer", "reading": True}))
            with b.lock:
                out = b.state(int(since) if since.isdigit() else 0)
                if b.dark and not b.unheard:
                    b.unheard = (time.monotonic(), out, True)
            if b.unheard:   # what was heard last; LiveTime is connected to the base station itself
                since, was, sends = b.unheard
                gone = time.monotonic() - since
                out = dict(was, timer=dict(was["timer"], laprf=dict(b.laprf)),
                           link=dict(was["link"], up=False, age=int(1000 * gone), sent=was["link"]["sent"] + (int(gone) if sends else 0)))
            if time.monotonic() < b.link_back:   # restarting: the base station still has what it last heard
                out = dict(b.before)
                out["link"] = dict(out["link"], up=False, age=int(1000 * (6 - b.link_back + time.monotonic())))
            if out["link"] and self.ota.blocks():
                out["link"]["up"] = False   # the update has the radio: the gate link polls nothing meanwhile
            self.send(200, json.dumps(out))
        elif path == "/api/timer" and not b.gate:
            with b.lock:
                self.send(200, json.dumps(b.timer_settings()))
        elif path == "/api/goggles" and b.gate and not b.old_goggles:
            with b.lock:
                self.send(200, json.dumps(b.goggles.json()))
        elif path in ("/api/course", "/api/splits") and b.gate and not b.course.old:
            with b.lock:
                b.state(0)
                since = int(parse_qs(url.query).get("since", ["0"])[0])
                self.send(200, json.dumps(b.course.json("course" in b.kept.items) if path == "/api/course" else {"ok": True, "timer_id": b.pair.use, **b.course.splits(since)}))
        elif path == "/api/timers" and b.gate and b.course.follow and not b.course.deaf:   # deaf: one that follows a single timer
            if b.sim.on:
                return self.sim_busy()
            with b.lock:
                b.pair.follow()
                self.send(200, json.dumps(b.course.followed(b.pair.timers, b.pair.use, {b.pair.use: (b.run, b.base_run), **{id: (o["run"], o["base_run"]) for id, o in b.others.items()}}, b.pair.others(), b.pair.back_now(), b.start_now())))
        elif path == "/api/kept" and b.gate and not b.kept.old:
            with b.lock:
                if b.kept.fail == "damaged":
                    return self.send(200, b.kept.text()[20:], "text/plain; charset=utf-8")
                if b.kept.fail:
                    return self.send(503, json.dumps({"ok": False, "error": "no memory"}))
                self.send(200, b.kept.text(), "text/plain; charset=utf-8")
        elif path == "/api/pair":
            with b.lock:
                self.send(200, json.dumps(b.pair.json()))
        elif path in ("/api/modes", "/api/laps") and b.theirs():   # nothing is read of what is its owner's
            self.send(200, json.dumps({"timer_id": b.pair.use, "log": {"works": True, "all": False, "newest": 0}} if path == "/api/modes" else
                                      {"timer_id": b.pair.use, "saved": {"works": True, "laps": 0, "all": False, "clearing": False, "area": 0, "newest": 0}}))
        elif path == "/api/modes" and b.modes.kind != "old":
            code, text = b.modes.answer(int(parse_qs(url.query).get("before", ["-1"])[0]))
            self.send(code, text.replace("{", f'{{"timer_id":{json.dumps(b.pair.use)},', 1) if b.gate and code == 200 else text)
        elif path == "/api/laps" and b.laps.kind != "old":
            code, text = b.laps.answer("GET", url.query)
            self.send(code, text.replace('"timer_id":null', f'"timer_id":{json.dumps(b.pair.use)}', 1) if b.gate else text)   # there it is not paired
        elif path == "/api/time":
            with b.lock:
                code, answer = b.time_api()
            self.send(code, json.dumps(answer))
        elif path == "/api/station" and b.gate:
            with b.lock:
                self.send(200, json.dumps(b.station()))
        elif path == "/api/hw":
            if b.offline():
                return self.stall()
            if not b.hw:
                return self.none()
            with b.lock:
                self.send(200, json.dumps(b.hw_report()))
        elif path in ("/status", "/log", "/update"):
            self.send(200, f"(mock) {path[1:]} page of the timer\n", "text/plain; charset=utf-8")
        else:
            self.none()

    def restart_against(self):
        """Why the base station does not restart for the simulator or a new number now, or None (Gate::simAgainst())."""
        b = self.board
        return ("a round is staged or runs: stop it first" if b.session.state != "idle" else "LiveTime runs a race" if b.laprf["race"]
                else "the timer's update is running" if self.ota.blocks() else None)

    def do_POST(self):
        b = self.board
        url = urlparse(self.path)
        path = url.path
        if path == "/update":
            return self.update()
        # All of it before the lock is taken: whoever sends half of it and goes away must not hold up everybody else.
        n = int(self.headers.get("Content-Length") or 0)
        self.body = self.rfile.read(n)
        if len(self.body) < n:
            self.close_connection = True
            return
        if path == "/mock/offline":
            secs = float(parse_qs(url.query).get("s", ["10"])[0])
            b.offline_until = time.monotonic() + secs
            return self.send(200, f"offline for {secs} s\n", "text/plain")
        if path == "/mock/address":   # ?refuse=: why it did not restart after all; ?lost=1: the answer to a new number gets lost; ?old=1: it has no numbers
            q = {k: v[0] for k, v in parse_qs(url.query, keep_blank_values=True).items()}
            b.address_why, b.address_lost, b.address_old = q.get("refuse") or None, q.get("lost") == "1", q.get("old") == "1"
            return self.send(200, "ok\n", "text/plain")
        if path == "/mock/power":
            q = {k: v[0] for k, v in parse_qs(url.query).items()}
            with b.lock:
                if q.get("board") == "test":   # firmware/test-timer: a small board on USB, with no battery and no GPS
                    b.source, b.battery, b.gps_state = "usb", False, "none"
                if q.get("source") in ("poe", "usb", "battery"):
                    b.source = q["source"]
                    if b.source != "battery" and b.dark:
                        b.dark, b.off_at, b.unheard = False, None, None
                    if b.source != "battery" and b.offline_until == float("inf"):
                        b.offline_until = time.monotonic() + 3   # outside power turns it on again
                if "mv" in q:
                    b.bat_mv = float(q["mv"])
                if "battery" in q:
                    b.battery = q["battery"] != "0"
                if "seen" in q:
                    b.seen = q["seen"] != "0"
                if "temp" in q:
                    b.temp_c = float(q["temp"])
                if "throttled" in q:
                    b.throttled = q["throttled"] != "0"
                if "faults" in q:
                    b.faults = int(q["faults"], 0)
            return self.send(200, f"power {b.source}, battery {'%.0f mV' % b.bat_mv if b.battery else 'none'}\n", "text/plain")
        if path == "/mock/modes":
            b.modes = mock_modes.Modes(parse_qs(url.query).get("kind", ["days"])[0], b.gate)
            return self.send(200, f"modes {b.modes.kind}\n", "text/plain")
        if path == "/mock/laps":
            b.save_laps(parse_qs(url.query).get("kind", ["days"])[0])
            return self.send(200, f"laps {b.laps.kind}\n", "text/plain")
        if path == "/mock/gps":
            state = parse_qs(url.query).get("state", [""])[0]
            b.gps_state = state if state in ("fix", "search", "setup", "silent") else None
            return self.send(200, f"gps {b.gps_state or 'automatic'}\n", "text/plain")
        if path == "/mock/ota":
            q = {k: v[0] for k, v in parse_qs(url.query).items()}
            with b.lock:
                if "fail" in q:
                    self.ota.fail_at = q["fail"] or None
                if "confirm_s" in q:
                    self.ota.confirm_s = float(q["confirm_s"])
                if "link" in q:
                    self.ota.link = q["link"] != "0"
                if "modem" in q:
                    self.ota.modem_ok = q["modem"] != "0"
                if "timer" in q:
                    self.ota.timer["id"] = q["timer"]
                if "version" in q:
                    self.ota.timer["version"] = q["version"]
                if "protocol" in q:
                    self.ota.timer["protocol"] = int(q["protocol"])
            return self.send(200, "ota mock set\n", "text/plain")
        if path == "/mock/detect":   # ?old=1: firmware without automatic detection (no `detect`), ?old=0 back
            q = parse_qs(url.query)
            b.old_detect = q.get("old", ["0"])[0] == "1"
            b.detect.unsure, b.detect.weak = ({int(x) for x in q.get(k, [""])[0].split(",") if x} for k in ("unsure", "weak"))
            b.detect.fly_ms = int(q.get("fly_ms", [mock_detect.FLY_MS])[0])
            return self.send(200, f"old {b.old_detect}\n", "text/plain")
        if path == "/mock/find":   # ?mhz=5732 or two with a comma, or none: the signals near the timer; &s=: give up after so long
            q = parse_qs(url.query)
            b.finder.air = [int(x) for x in q.get("mhz", [""])[0].split(",") if x]
            b.finder.search_s = float(q.get("s", [mock_find.SEARCH_S])[0])
            return self.send(200, "find mock set\n", "text/plain")
        if path == "/mock/clock":   # ?gps=0: a board without a GPS, whose time comes from the page; ?off=<s>: another page's clock, so far ahead
            q = parse_qs(url.query)
            b.wall["gps"] = q.get("gps", ["1"])[0] == "1"
            b.wall["off"] = int((time.time() + float(q["off"][0])) * 1000) - b.now_ms() if "off" in q else None
            return self.send(200, "clock mock set\n", "text/plain")
        if path == "/mock/kept" and b.gate:   # ?old=1|0: without /api/kept; ?wipe=1; ?restart=1: power off and on; ?save=1; ?max=; ?error=text; ?fail=1|damaged|0: no memory to hand it out, or its first line is cut
            q = {k: v[0] for k, v in parse_qs(url.query).items()}
            with b.lock:
                k = b.kept
                k.fail = q.get("fail", k.fail).replace("0", "")
                k.old, k.max, k.error = q.get("old", str(int(k.old))) == "1", int(q.get("max", k.max)), q.get("error")
                for do in ("save", "restart", "wipe"):
                    if do in q:
                        getattr(k, do)()
            return self.send(200, "kept mock set\n", "text/plain")
        if path == "/api/kept" and b.gate and not b.kept.old:   # also beside the simulator and during a round: nothing here goes to the timer
            with b.lock:
                q = parse_qs(url.query)
                code, answer = b.kept.change(q.get("store", [""])[0], self.body, q.get("read", [""])[0])
                return self.send(code, json.dumps(answer))
        if path == "/mock/timers" and b.gate:   # ?id=&up=0&..: one that does not count; ?bare=1: told without those; ?speed=: how it talks with them
            q = {k: v[0] for k, v in parse_qs(url.query, keep_blank_values=True).items()}
            with b.lock:
                b.course.bare = q.pop("bare", str(int(b.course.bare))) == "1"
                b.course.speed = q.pop("speed", b.course.speed)
                it = b.course.beside.setdefault(q.pop("id", ""), {})
                for k, v in q.items():
                    it[k] = None if v == "" else v if k in ("source", "charge", "board") else float(v) if k == "snr" else int(v) if k in ("bat_pct", "loss") else v == "1"
            return self.send(200, "timers mock set\n", "text/plain")
        if path == "/mock/course" and b.gate:   # ?scene=two|three|none; ?case= of the next lap; ?deaf=1|0; ?follow=none|up|down|channel|room|gone; ?room=0|1; ?old=1|0
            q = {k: v[0] for k, v in parse_qs(url.query).items()}
            with b.lock:
                c = b.course
                c.old, c.deaf = q.get("old", str(int(c.old))) == "1", q.get("deaf", str(int(c.deaf))) == "1"
                if "follow" in q:
                    c.follow = None if q["follow"] == "none" else q["follow"]
                if q.get("case") in CASES:
                    c.next.append(q["case"])
                if "scene" in q:
                    if len(b.pair.timers) < 2:
                        b.pair.scene("three")
                    c.scene(q["scene"], [t["id"] for t in b.pair.timers])
                    b.kept.set("course", c.text())
                if "room" in q:
                    c.room = q["room"] == "1"
                    if not c.room:
                        c.set([])
            return self.send(200, "course mock set\n", "text/plain")
        if path in ("/api/course", "/api/splits") and b.gate and not b.course.old:
            f = self.form()
            with b.lock:
                if path == "/api/splits":
                    if f.get("timer", b.pair.use) != b.pair.use:
                        return self.other_timer("another timer is in use now")
                    if f.get("boot") != str(b.run):
                        return self.send(400, json.dumps({"ok": False, "error": "the timer has started again"}))
                    b.course.out = set(filter(None, f.get("out", "").split(",")))
                    return self.send(200, json.dumps({"ok": True}))
                why = b.course.change(f)
                if not why:
                    b.kept.set("course", b.course.text())
                return self.send(400 if why else 200, json.dumps({"ok": False, "error": why} if why else {"ok": True, "rev": b.course.rev}, ensure_ascii=False))
        if path == "/mock/goggles" and b.gate:   # ?error=text or none; ?old=1: a base station without /api/goggles, ?old=0 back; the rest in mock_goggles.py
            q = {k: v[0] for k, v in parse_qs(url.query).items()}
            b.old_goggles = q.get("old") == "1"
            b.goggles.poke(q)
            return self.send(200, "goggles mock set\n", "text/plain")
        if path == "/mock/sim":
            with b.lock:
                said = b.sim.mock({k: v[0] for k, v in parse_qs(url.query).items()})
            return self.send(200, said + "\n", "text/plain")
        if path == "/mock/pair":
            q = {k: v[0] for k, v in parse_qs(url.query, keep_blank_values=True).items()}
            with b.lock:
                p = b.pair
                if b.gate:
                    p.picture = q.get("picture", "1") == "1"
                    p.older = q.get("older", str(int(p.older))) == "1"
                    if "scene" in q:
                        p.scene(q["scene"])
                        b.others = {}
                    if "old_row" in q:
                        p.no_age = q["old_row"] == "1"
                    if "restart" in q:   # all that is not in its flash is gone
                        p.step, p.why, p.found = "idle", None, []
                    if "fail" in q:
                        p.fail = {q["fail"]: q.get("why", mock_pair.NOT_ANSWERED)}
                    for k in ("find_s", "key_s", "row_s", "add_s", "join_s", "stop_s", "aside_s", "hear_s"):
                        setattr(p, k, float(q.get(k, getattr(p, k))))
                    if "aside_over" in q and p.aside:   # nothing was done for as long as it waits
                        p.aside["until"] = time.monotonic()
                    p.same_boot = q.get("same_boot", str(int(p.same_boot))) == "1"
                    p.empty = q.get("empty", str(int(p.empty))) == "1"
                    p.no_id = q.get("no_id", str(int(p.no_id))) == "1"
                    if "friend" in q:
                        p.friend(q["friend"], int(q["flew_s"]) if "flew_s" in q else None, q.get("used") == "1")
                        if q["friend"] == "restart" and p.KALLES in b.others:   # a new start the next time, without the round
                            b.others.pop(p.KALLES)["laps"].close()
                    if "seats" in q:   # which of Kalle's are his, a bit each; none: not told yet
                        p.owner_seats = int(q["seats"]) if q["seats"] else None
                        for t in p.timers:
                            t["owner_seats"] = None if t["mine"] else p.owner_seats
                    if "guest" in q and p.use:
                        p.used(q["guest"], q.get("round") == "1", None if q.get("off") == "" else [int(x) for x in q.get("off", "").split(",") if x])
                    if "start" in q:
                        b.no_start = None if q["start"] == "1" else (False, q["start"])
                else:
                    if "owner" in q:
                        p.state, p.owner, p.guest = "paired", q["owner"], {"by": q["guest"]} if "guest" in q else None
                    if "state" in q:   # unpaired or damaged
                        p.state, p.owner, p.guest, p.erased = q["state"], "", None, q.get("erased") == "1"
                    if "by" in q:
                        p.exchange(q["by"])
                    if "add" in q:
                        p.paired(q["add"] == "1")
            return self.send(200, "pair mock set\n", "text/plain")
        if path == "/mock/lost" and b.gate:   # ?cmd=, or none to clear; &next=1: the next one is lost on the way; &timer=: of one beside the one in use
            q = {k: v[0] for k, v in parse_qs(url.query).items()}
            if q.get("next") == "1" and "timer" in q:
                with b.lock:
                    b.follows(q["timer"])
                    b.others[q["timer"]]["lose"][q["cmd"]] = q.get("refuse")
                return self.send(200, "lost there\n", "text/plain")
            c, why = q.get("cmd"), q.get("refuse")
            if c not in LOST:
                b.cmd_lost, b.cmd_error, b.lose = None, None, {}
            elif q.get("next") == "1":
                b.lose[c] = why
            else:
                b.lost(c, lost_text(c, why))
            return self.send(200, f"lost {b.cmd_lost}, next {b.lose}\n", "text/plain")
        if path == "/mock/waiting" and b.gate:   # ?what=the change of seat 3[&sending=0], or none; &late=1: the last one lost was done after all
            q = {k: v[0] for k, v in parse_qs(url.query).items()}
            b.cmd_waiting = {"what": q["what"], "sending": q.get("sending") != "0", "since": time.monotonic()} if "what" in q else None
            if q.get("late") == "1":
                b.cmd_late, b.cmd_lost, b.cmd_error = b.cmd_late + 1, None, None
            return self.send(200, f"waiting {b.cmd_waiting}, late {b.cmd_late}\n", "text/plain")
        if path == "/mock/late" and b.gate:
            b.late_ms = int(parse_qs(url.query).get("ms", ["0"])[0])
            return self.send(200, f"late {b.late_ms} ms\n", "text/plain")
        if path == "/mock/race":
            b.old_race = parse_qs(url.query).get("old", ["0"])[0] == "1"
            return self.send(200, f"old {b.old_race}\n", "text/plain")
        if path == "/mock/link" and b.gate:
            q = {k: v[0] for k, v in parse_qs(url.query).items()}
            with b.lock:
                b.unheard = None if q.get("up", "1") != "0" else (time.monotonic(), b.state(0), q.get("modem", "1") != "0")
            return self.send(200, f"heard {b.unheard is None}\n", "text/plain")
        if path == "/mock/rest" and b.gate:
            on = parse_qs(url.query).get("on", ["1"])[0]
            b.resting = None if on == "old" else on == "1"
            return self.send(200, f"resting {b.resting}\n", "text/plain")
        if path == "/mock/drop" and b.gate:
            n = int(parse_qs(url.query).get("n", ["3"])[0])
            with b.lock:
                b.next_no += n
                b.dropped += n
            return self.send(200, f"dropped {b.dropped}\n", "text/plain")
        if path == "/mock/flood":
            q = parse_qs(url.query)
            with b.lock:
                b.advance()
                for seat in q["seat"][0].split(","):
                    b.report(int(seat), b.sim_ms - int(q.get("ago", ["0"])[0]), 3300)
            return self.send(200, "flown\n", "text/plain")
        if path == "/mock/signal":
            q = {k: float(v[0]) for k, v in parse_qs(url.query).items()}
            with b.lock:
                b.held[int(q.get("seat", 0))] = (int(q.get("level", 3600)), b.sim_ms + 1000 * q.get("s", 8))
            return self.send(200, "held\n", "text/plain")
        if path == "/mock/pass":   # ?seat=0&ms=90000,100000: flown over the timer in use at those times of its clock; ?forget=1: it no longer has those before; &doubt=1: it is not sure of them
            q = {k: v[0] for k, v in parse_qs(url.query).items()}
            with b.lock:
                if q.get("forget") == "1":
                    b.passes = []
                for ms in filter(None, q.get("ms", "").split(",")):
                    b.add_pass(int(q.get("seat", "0")), int(ms), 3000, **({"doubt": 1} if q.get("doubt") == "1" else {}))
            return self.send(200, f"{len(b.passes)} passes\n", "text/plain")
        if path == "/mock/air":
            with b.lock:
                b.set_air(parse_qs(url.query))
            return self.send(200, "air set\n", "text/plain")
        if path == "/mock/laprf":
            q = parse_qs(url.query)
            b.laprf = {"client": q.get("client", ["1"])[0] != "0", "race": int(q.get("race", ["0"])[0])}
            return self.send(200, f"laprf {b.laprf}\n", "text/plain")
        if path == "/mock/station":
            q = parse_qs(url.query)
            b.station_old = q.get("old", ["0"])[0] == "1"
            b.station_fail = q.get("fail", ["0"])[0] == "1"
            b.station_beside = q.get("beside", ["1"])[0] == "1"
            b.held_most = int(q.get("held", ["4"])[0])
            b.station_upload_s = float(q.get("upload_s", ["0"])[0])
            if q.get("restart", ["0"])[0] == "1":
                with b.lock:
                    b.restart_station(int(q.get("reading", ["1000"])[0]), q.get("null", ["0"])[0] == "1", float(q.get("older_s", ["0"])[0]))
            for k in self.ota.back_s:
                if f"{k}_s" in q:
                    self.ota.back_s[k] = float(q[f"{k}_s"][0])
            if "version" in q:
                b.station_fw = {"version": q["version"][0], "id": q.get("id", ["0123456789abcdef"])[0],
                                "on_trial": False, "protocol": int(q.get("protocol", [str(b.station_fw.get("protocol", 1))])[0])}
            elif "protocol" in q:
                b.station_fw["protocol"] = int(q["protocol"][0])
            self.ota.protocol = b.station_fw.get("protocol", 1)
            return self.ok()
        if path == "/mock/idle":
            b.idle = parse_qs(url.query).get("on", ["1"])[0] != "0"
            return self.send(200, f"idle {b.idle}\n", "text/plain")
        if path == "/mock/safe" and not b.gate:
            on = parse_qs(url.query).get("on", ["1"])[0]
            with b.lock:
                b.restart_timer()
                b.offline_until, b.safe, b.stuck = 0.0, on in ("1", "stuck"), on == "stuck"
            return self.send(200, f"safe {on}\n", "text/plain")
        if path == "/mock/scan":
            b.scan_state = parse_qs(url.query).get("state", ["scanning"])[0]
            return self.send(200, f"scan {b.scan_state}\n", "text/plain")
        if b.offline():
            return self.stall()
        if b.gate and path.startswith("/api/") and b.sim.away():
            self.close_connection = True
            return
        with b.lock:
            if b.sim.on and path in ("/api/laps", "/api/pair", "/api/ota"):
                return self.sim_busy()
            if b.gate and path in ("/api/laps", "/api/ota") and (b.pair.radio() or b.pair.step == "forgetting"):
                return self.ok(False, "a timer is being paired" if b.pair.radio() else "a timer is being forgotten")
            of = self.form().get("timer") if b.gate and path in ("/api/laps", "/api/splits", "/api/ota", "/api/goggles", "/api/time") else None
            if of is not None and of != b.pair.use:
                return self.other_timer("another timer is in use now")
            if b.gate and path in ("/api/laps", "/api/ota") and b.lent():
                return self.ok(False, mock_pair.GUEST_THERE)
            if path in ("/api/laps", "/api/ota") and b.theirs():
                return self.ok(False, ONLY_OWNER)
            if path == "/api/laps" and b.laps.kind != "old":
                f = self.form()
                if b.gate and b.pair.use and not of:
                    return self.other_timer("need timer=<id>: the one meant")
                if b.gate and not (f.get("clear") and f.get("area")):
                    return self.ok(False, "need clear=<newest>&area=<area>")
                return self.send(*b.laps.answer("POST", self.body.decode()))
            if b.sim.on and path in ("/api/cmd", "/api/ota", "/api/ota/package", "/api/station/firmware"):
                return self.sim_busy()
            if path == "/api/address" and b.gate and not b.address_old:
                n = self.form().get("number", "")
                if n not in list("123456789"):
                    return self.ok(False, "number must be 1 to 9")
                moves = int(n) != b.address
                why = ("the base station is a simulator's game controller now: turn that off first" if b.sim.on else self.restart_against()
                       or ("a timer is being paired: finish or cancel that first" if b.pair.radio() else None))
                if moves and why:
                    return self.ok(False, why)
                if moves:   # nobody is at the old address any more, unless it is refused after all (/mock/address?refuse=)
                    b.offline_until = time.monotonic() + (2 if b.address_why else float("inf"))
                    b.address = b.address if b.address_why else int(n)
                if b.address_lost:
                    self.close_connection = True
                    return
                return self.send(200, json.dumps({"ok": True, "restarting": moves, **address(int(n))}))
            if path == "/api/sim" and b.gate and not b.sim.old:
                why, restarts = b.sim.change(self.form(), b.goggles.pilots, self.restart_against())
                return self.ok(False, why) if why else self.send(200, json.dumps({"ok": True, "restarting": restarts}))
            if path == "/api/cmd":
                if b.gate and (b.pair.radio() or b.pair.step == "forgetting"):
                    return self.ok(False, "a timer is being paired" if b.pair.radio() else "a timer is being forgotten")
                f = self.form()
                if not b.gate:   # the timer's own page: there is no other
                    f.pop("timer", None)
                    return self.cmd(f)
                use = b.pair.use
                id = f.pop("timer", use)
                if not b.follows(id):
                    return self.other_timer("no such timer is followed now")
                if b.lent(id):
                    return self.ok(False, mock_pair.GUEST_THERE)
                if f.get("cmd") in OWNERS and b.theirs(id):
                    return self.ok(False, ONLY_OWNER)
                if id == use:
                    return self.cmd(f)
                b.swap(id, use)
                try:
                    if not b.heard(id) and f.get("cmd") in LOST:
                        b.lose[f["cmd"]] = None
                    return self.cmd(f)
                finally:
                    b.swap(use, id)
            if path == "/api/ota" and b.gate:
                f = self.form()
                if f.get("action") == "start" and b.pair.use and not of:
                    return self.other_timer("need timer=<id>: the one meant")
                if f.get("action") == "start":   # the timer refuses while a round or an auto-start countdown runs
                    st_ = b.session.state
                    why = ("auto-start is counting down to the next round: stop it first" if st_ == "waiting"
                           else "LiveTime runs a race: stop it first" if b.laprf["race"]
                           else "a race is running" if st_ != "idle" else self.ota.begin())
                    return self.ok(why is None, why or "")
                if f.get("action") == "cancel":
                    self.ota.cancel()
                    return self.ok()
                return self.ok(False, "action must be start or cancel")
            if path == "/api/ota/package" and b.gate:
                if self.ota.step not in ("idle", "done", "failed"):
                    return self.ok(False, "an update is running")
                data = mock_ota.multipart_file(self.body, self.headers.get("Content-Type", ""))
                why = self.ota.load(data) if data else "need a file"
                return self.ok(why is None, why or "")
            if path == "/api/station/firmware" and b.gate:
                if b.station_old:
                    return self.none()
                st_ = b.session.state
                late = b.station_beside and self.ota.step in ("verify", "reboot", "confirm")   # nothing left to send
                why = ("the timer's update is running" if self.ota.step not in ("idle", "done", "failed") and not late
                       else "auto-start is counting down to the next round: stop it first" if st_ == "waiting"
                       else "LiveTime runs a race: stop it first" if b.laprf["race"]
                       else "a race is running" if st_ != "idle" else None)
                if why:
                    return self.ok(False, why)
                data = mock_ota.multipart_file(self.body, self.headers.get("Content-Type", ""))
                time.sleep(b.station_upload_s)   # with the lock: nothing else is answered
                self.ota.advance()
                late = late and self.ota.step != "done"
                why = b.station_flash(data, wait=late) if data else "not an update package"
                if why is None and late:
                    b.station_tick(self.ota)
                elif why is None:
                    self.ota.restarted(b.offline_until)
                return self.send(200, json.dumps({"ok": True, "waits": late})) if why is None else self.ok(False, why)
            if path == "/api/time":
                code, answer = b.time_api(self.form())
                return self.send(code, json.dumps(answer))
            if path == "/api/pair":
                busy = "a race is running" if b.session.state != "idle" else "LiveTime runs a race" if b.laprf["race"] else None
                if b.gate and not b.pair.radio():   # what was heard last, should this take the radio
                    heard = b.pair.use and not b.pair.silent() and time.monotonic() >= b.quiet_until and not b.unheard
                    b.searching = (time.monotonic(), b.state(0), b.next_no - b.first_no) if heard else None
                why = b.pair.act(self.form(), busy or "an update is running" if b.gate and self.ota.blocks() else busy)
                return self.ok(why is None, why or "")
            if path == "/api/goggles" and b.gate and not b.old_goggles:
                code, why = b.goggles.change(self.form(), b.run, [r["start"] for r in b.session.rounds[-1:]] if b.session.busy() else [])
                return self.send(code, json.dumps({"ok": False, "error": why} if why else {"ok": True}))
            if b.gate:
                return self.none()
            if path == "/api/name":
                name = self.form().get("name", "")
                good = 1 <= len(name) <= 32 and all(c.isdigit() or "a" <= c <= "z" or c == "-" for c in name) \
                    and not name.startswith("-") and not name.endswith("-")
                if good:
                    b.name = name
                return self.ok(good, "use 1-32 letters, digits or -, not starting or ending with -")
            if path == "/api/leds":
                f = self.form()
                L = b.leds
                if f.get("brightness", "").isdigit() and 0 <= int(f["brightness"]) <= 100:
                    L["brightness"] = int(f["brightness"])
                if f.get("flashMs", "").isdigit() and 50 <= int(f["flashMs"]) <= 3000:
                    L["flashMs"] = int(f["flashMs"])
                if f.get("beep", "").isdigit():
                    L["beep"] = f["beep"] != "0"
                if colour(f.get("idle", "")):
                    L["idle"] = "#" + rgb(f["idle"])
                for i in range(SEATS):
                    v = f.get(f"p{i + 1}", "")
                    if colour(v):
                        L["pilot"][i] = "#" + rgb(v)
                return self.ok()
            if path == "/api/leds/test":
                return self.ok()
            if path == "/api/hw/test":
                if not b.hw:
                    return self.none()
                try:
                    what = json.loads(self.body or b"{}").get("what")
                except ValueError:
                    what = None
                if what in ("buzzer", "leds"):
                    return self.send(200, '{"ok":true}')
                if what == "lora_tx":
                    time.sleep(0.6)
                    return self.send(200, '{"ok":true,"sent":5,"tx_done":5}')
                return self.send(400, "unknown test\n", "text/plain")
        self.none()

    def race_cmd(self, b, what, f):
        """cmd=start|stop|format|session: (ok, why not), as webui.cpp and base_api.cpp answer."""
        se = b.session
        if what == "start":   # no delay: the format's random one
            if b.laprf["race"]:
                return False, "a LapRF client (LiveTime) runs a race"
            if se.busy():
                return False, "a round is staged or running"
            by = f.get("by")   # as race_json.cpp startBy
            if by is not None:
                if not clock_time(by):
                    return False, "by must be a time on the timer's clock"
                left = (int(by) - b.now_ms() + (1 << 31)) % (1 << 32) - (1 << 31)
                if left < 0:
                    return False, "the start came too late"
                if left > 30000:
                    return False, "the start's time does not fit the timer's clock: press Start again"
            d = f.get("delay")
            delay = se.delay_for(b.rng.randrange(1 << 30)) if d is None else int(d) if d.isdigit() else -1
            final = f.get("final") == "1"
            laps = int(f["laps"]) if final and f.get("laps", "").isdigit() else 0
            if not se.start(b.now_ms(), delay, final, laps):
                return False, "delay must be 0-60000 ms, a final's laps 1-50"
            return True, ""
        if what == "stop":
            start = f.get("start", "")   # of the round it is for, as race_json.cpp stopStart
            if clock_time(start) and se.busy() and se.rounds[-1]["start"] != int(start):
                why = "another round has started since"
                if not b.gate:
                    return False, why
                b.losing.append((time.monotonic() + 0.3, what, lost_text(what, why, "")))   # the timer says it over the radio
                return True, ""
            se.stop(b.now_ms())
            return True, ""
        if se.busy():   # format and session wait for the round
            return False, "a round is staged or runs: stop it first" if b.gate else "not while a round is staged or runs"
        if what == "format":
            err = se.set_format(f)
            return err is None, err or ""
        se.clear()
        return True, ""

    def other_timer(self, why):
        return self.send(400, json.dumps({"ok": False, "error": why, "other_timer": True, "timer_id": self.board.pair.use}))

    def cmd(self, f):
        """POST /api/cmd, checked like gate::setSlotArgs."""
        b = self.board
        if b.gate and self.ota.blocks():
            return self.ok(False, "the timer's firmware is being updated")
        what = f.get("cmd")
        if b.gate and what in b.lose:   # taken by the base station, never carried out by the timer
            b.losing.append((time.monotonic() + 1.2, what, lost_text(what, b.lose.pop(what), f.get("seat", ""))))
            return self.ok()
        if b.resting:   # a command wakes it
            b.resting = False
        if b.cmd_lost == what:   # one of its kind goes through
            b.cmd_lost, b.cmd_error = None, None
        if what in ("start", "stop", "format", "session"):
            before = (b.session.rounds[-1]["start"] if b.session.rounds else 0, b.session.json())
            good, why = self.race_cmd(b, what, f)
            if good and what == "start" and b.late_ms:
                b.late = (time.monotonic() + b.late_ms / 1000, *before)
            return self.ok(good, why)
        if what == "power":   # what is left out stays; 64 mA and 16 mV steps, rounded down
            ps = dict(b.psettings)
            try:
                if "charge" in f:
                    ps["charge"] = int(f["charge"]) != 0
                if "max_ma" in f:
                    ps["max_ma"] = int(f["max_ma"])
                if "full_mv" in f:
                    ps["full_mv"] = int(f["full_mv"])
            except ValueError:
                return self.ok(False, "max_ma must be 256-1024, full_mv 4000-4208")
            if not (256 <= ps["max_ma"] <= 1024 and 4000 <= ps["full_mv"] <= 4208):
                return self.ok(False, "max_ma must be 256-1024, full_mv 4000-4208")
            ps["max_ma"] = ps["max_ma"] // 64 * 64
            ps["full_mv"] = 4000 + (ps["full_mv"] - 4000) // 16 * 16
            b.psettings = ps
            return self.ok()
        if what == "saving":   # what is left out stays (the base station, once it has read them back from the timer)
            keys = ("rest", "rest_min", "looks_per_s", "eth_off", "gps_sleep")
            sv = dict(b.saving)
            try:
                for k in keys:
                    if k in f:
                        sv[k] = int(f[k]) if k in ("rest_min", "looks_per_s") else int(f[k]) != 0
            except ValueError:
                return self.ok(False, "rest_min must be 1-240, looks_per_s 1-8")
            if not (1 <= sv["rest_min"] <= 240 and 1 <= sv["looks_per_s"] <= 8):
                return self.ok(False, "rest_min must be 1-240, looks_per_s 1-8")
            b.saving = sv
            return self.ok()
        if what in ("detect", "calibrate", "find") and b.old_detect:
            return self.ok(False, "unknown cmd")
        in_race = (("LiveTime runs a race" if b.gate else "a LapRF client (LiveTime) runs a race") if b.laprf["race"]
                   else "a round is staged or runs" if b.session.busy() else None)
        if in_race and b.gate:
            in_race += ": stop it first"
        if what == "listen" and b.air:
            if f.get("on") not in ("0", "1"):
                return self.ok(False, "need on (0 or 1)")
            b.air.on = f["on"] == "1"
            return self.ok()
        if what == "find":
            if f.get("on") not in ("0", "1"):
                return self.ok(False, "need on (0 or 1)")
            if f["on"] == "1" and in_race:
                return self.ok(False, in_race)
            b.finder.set(f["on"] == "1")
            return self.ok()
        if what == "detect":
            if "mode" in f and in_race:
                return self.ok(False, in_race)
            err = b.detect.set(f)
            return self.ok(err is None, err or "")
        if what == "calibrate":   # seat=N|all, step=fly|cancel
            seat, step = f.get("seat"), f.get("step")
            if seat is None or step not in ("fly", "cancel"):
                return self.ok(False, "need seat (0-7 or all) and step (fly or cancel)")
            if seat != "all" and not (seat.isdigit() and int(seat) < SEATS):
                return self.ok(False, "seat must be 0-7 or all")
            seats = range(SEATS) if seat == "all" else [int(seat)]
            if step != "cancel":   # fly only on the seats that are on
                seats = [i for i in seats if b.slots[i]["on"]]
                if not seats:
                    return self.ok(False, "no such seat is on")
                if in_race:
                    return self.ok(False, in_race)
                if b.detect.mode != "tuned":
                    return self.ok(False, "its pass detection is not in mode tuned" if b.gate else "only in mode tuned")
            b.detect.calibrate(seats, step, b.sim_ms)
            return self.ok()
        if what == "restart":
            if b.gate:
                why = ("a race is running" if b.session.busy() else "LiveTime runs a race: stop it first" if b.laprf["race"]
                       else "auto-start is counting down to the next round: stop it first" if b.session.state == "waiting"
                       else "the timer cannot be restarted from here (older firmware)" if b.resting is None else None)
            else:
                why = "not while a round is staged or runs" if b.session.busy() else None
            if why:
                return self.ok(False, why)

            def restart():
                with b.lock:
                    b.before = b.state(0) if b.gate else None
                    b.restart_timer()
                    if b.stuck:
                        b.offline_until = float("inf")
            threading.Timer(1, restart).start()
            return self.ok()
        if what == "poweroff":
            if b.source != "battery":
                return self.ok(False, "not on battery")
            b.off_at = time.monotonic() + 12
            return self.ok()
        if what != "slot":
            return self.ok(False, "unknown cmd" if what else "need cmd")
        try:
            seat, on, mhz, t = (int(f[k]) for k in ("seat", "on", "mhz", "t"))
        except (KeyError, ValueError):
            return self.ok(False, "need seat, on, mhz and t")
        if not (0 <= seat < SEATS and on in (0, 1) and 0 <= t <= 4096) or (on and not 5180 <= mhz <= 5917):
            return self.ok(False, "value out of range")
        s = b.slots[seat]
        s.update(on=on, f=mhz, t=t)
        if on and seat not in b.pilots:
            b.pilots[seat] = Pilot(b.rng, 14.0, 2000, 1600)
        if not on:
            s["r"] = 0
        return self.ok()

    def update(self):
        """Like eth.cpp: raw firmware.bin body, text reply, then a restart."""
        b = self.board
        total = int(self.headers.get("Content-Length") or 0)
        if total == 0:
            return self.send(400, "empty upload\n", "text/plain; charset=utf-8")
        got, first = 0, None
        while got < total:
            chunk = self.rfile.read(min(65536, total - got))
            if not chunk:
                return
            first = chunk[0] if first is None else first
            got += len(chunk)
            time.sleep(0.02)   # a board writes flash at about this pace
        if first != 0xE9:
            return self.send(400, "not an ESP32 app image (send firmware.bin)\n", "text/plain; charset=utf-8")
        self.send(200, "OK: c5-laptimer 1.2.4-mock (Dec 19 2026 21:00:00) written to ota_0, restarting. "
                       "It is kept only if it gets back on the network.\n", "text/plain; charset=utf-8")
        with b.lock:
            b.restart_timer()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--no-hw", action="store_true", help="answer 404 on /api/hw, like older firmware")
    ap.add_argument("--gate", action="store_true", help="answer as the base station does, over the gate link")
    ap.add_argument("--air", action="store_true", help="a timer that listens, with one channel on, two who fly and one who comes and goes")
    ap.add_argument("--seed", type=int, default=5)
    ap.add_argument("--live", action="store_true", help="reload the page when it changes")
    ap.add_argument("--published", metavar="DIR", help="with --gate: the newest published firmware from DIR, not GitHub")
    ap.add_argument("--cloud", action="store_true", help="the page takes an http address for live links: cloud/, npm run dev, on this computer")
    args = ap.parse_args()
    Handler.board = Board(args.seed, not args.no_hw, args.gate)
    if args.air:
        Handler.board.set_air({"empty": ["1"], "fly": ["5658", "5769"], "guest": ["5806"]})
    Handler.live = args.live
    Handler.published = args.published
    Handler.cloud = args.cloud
    try:
        mock_host.all_of_them()
    except (OSError, subprocess.CalledProcessError) as e:
        print(f"/api/modes and /api/laps will fail, their programs cannot be built: {e}", file=sys.stderr)
    server = ThreadingHTTPServer((args.host, args.port), Handler)
    server.daemon_threads = True
    print(f"mock {'base station' if args.gate else 'timer'} on http://{args.host}:{server.server_port}/ (Ctrl-C stops it)")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
