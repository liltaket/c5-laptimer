"""Does the page's mock server (firmware/webui-dev/mock_server.py --gate) answer as the base station does?

Both get the same questions in the same states: the base station's own code (page_host.cpp) and the mock. Compared are the
status, the fields and their kinds, whose answer it is, the headers the page reads and what a refusal says. What may differ is
in MAY, each with its reason. A mock that has drifted lets a page pass its tests that fails on the base station.

    python3 basestation/test/test_mock.py [-v]      -v: each question
"""
import http.client
import json
import os
import re
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import page_host  # noqa: E402

MOCK = os.path.join(HERE, "../../firmware/webui-dev/mock_server.py")
G, O = "GET", "POST"
MAY = [   # (address, field or "error", why)
    ("", r"\.mock(\b.*)?$", "the mock's own, for the page's tests"),
    ("/api/state", r"\.link\.(foreign|gaps|lost|send_fails|rtt_max_ms|timer_bad(\..*)?)$", "for a person who looks for a fault: the page does not read them"),
    ("/api/timers", r"\.(from|to)_timer\.rssi$", "the page does not read it"),
    ("/api/station", r"\.(laprf|radio|start|usb_net|usb_repairs)$", "the page does not read them"),
    ("/api/pair", r"^error$", "the list of what it takes, in another order"),
]
KINDS_MAY = [   # null at one of them, for what they have around them
    r"\.air$", r"\.gps\.", r"\.detect\.seats\[\]\.(floor|peak|enter|exit|held_top)$", r"\.noise(_peak)?$", r"\.timers\[\]\.(kept|lent)$", r"\.link\.(age|rtt_ms)$", r"\.items\[\]\.(utc|from)$",
]


def ask(port, how, path, body=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    try:
        c.request(how, path, None if body is None else body.encode(), {} if body is None else {"Content-Type": "text/plain"})
        r = c.getresponse()
        text = r.read().decode()
        try:
            answer = json.loads(text)
        except ValueError:
            answer = text
        return r.status, answer, {k.lower(): v for k, v in r.getheaders()}
    finally:
        c.close()


def shape(v, at="", out=None):
    """Each field and the kinds of value it has."""
    out = {} if out is None else out
    kind = "null" if v is None else "bool" if isinstance(v, bool) else "number" if isinstance(v, (int, float)) else type(v).__name__
    out.setdefault(at, set()).add(kind)
    for k, x in v.items() if isinstance(v, dict) else (("[]", x) for x in v) if isinstance(v, list) else ():
        shape(x, at + (k if k == "[]" else f".{k}"), out)
    return out


def differ(path, real, mock, ids):
    (rs, rj, rh), (ms, mj, mh) = real, mock
    may = lambda field: any(path.startswith(a) and re.search(f, field) for a, f, _ in MAY)
    if rs != ms:
        return [f"status {rs}, the mock {ms}: {str(rj)[:120]} | {str(mj)[:120]}"]
    if not isinstance(rj, dict) or not isinstance(mj, dict):
        return [] if type(rj) is type(mj) else [f"another kind of answer: {str(rj)[:100]!r}, the mock {str(mj)[:100]!r}"]
    out, a, b = [], shape(rj), shape(mj)
    for f in sorted(a.keys() ^ b.keys()):
        up = f[:-2] if f.endswith("[]") else f.rsplit(".", 1)[0]
        if up in a and up in b and ("dict" in a[up] and "dict" in b[up]) and not f.endswith("[]") and not may(f):
            out.append(f"{f} only {'here' if f in a else 'in the mock'}")
    for f in sorted(a.keys() & b.keys()):
        if a[f] != b[f] and not may(f) and not (a[f] ^ b[f] <= {"null", "dict", "number", "str", "bool", "list"} and any(re.search(k, f) for k in KINDS_MAY)):
            out.append(f"{f} is {'/'.join(sorted(a[f]))}, in the mock {'/'.join(sorted(b[f]))}")
    if rs >= 400 and rj.get("error") != mj.get("error") and not may("error"):
        out.append(f"it says {rj.get('error')!r}, the mock {mj.get('error')!r}")
    whose = lambda j, n: next((k for k in ("use", "other") if j.get("timer_id") == n[k]), j.get("timer_id"))
    if whose(rj, ids[0]) != whose(mj, ids[1]):
        out.append(f"of the timer {whose(rj, ids[0])}, in the mock {whose(mj, ids[1])}")
    for h in ("x-kept", "x-news", "x-ask"):
        if (h in rh) != (h in mh):
            out.append(f"header {h} only {'here' if h in rh else 'in the mock'}")
    return out


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Pair:
    """The base station's code and the mock, each with two timers of its own that it is paired with."""
    def __init__(self, timers=2):
        self.ports, self.bad, self.asked = [free_port(), free_port()], [], 0
        self.runs = [subprocess.Popen([page_host.host(), str(self.ports[0])]),
                     subprocess.Popen([sys.executable, "-I", MOCK, "--gate", "--port", str(self.ports[1])], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)]
        for port in self.ports:
            for _ in range(1200):   # a minute: the mock's first start on a cold machine has taken 13 s
                try:
                    ask(port, G, "/api/pair")
                    break
                except OSError:
                    time.sleep(0.05)
            else:
                self.__exit__()
                raise AssertionError(f"{'the mock' if port == self.ports[1] else 'page_host'} did not start")
        try:
            self.start(timers)
        except BaseException:
            self.__exit__()
            raise

    def start(self, timers):
        self.real(*(f"there=0&timer={i}" for i in range(timers, 3)), "run=8000", *(f"pair={i}" for i in range(timers)), "run=60000")
        if timers:
            assert ask(self.ports[0], O, "/api/pair", "do=cancel")[0] == 200   # over with: it still says that the last one was added
            self.mock(f"pair?scene={'one' if timers == 1 else 'two'}&hear_s=0", "course?follow=up")
            if timers == 2:   # it follows one beside the one in use once that has been in use
                self.use_other()
                self.use_other()
                self.real("run=60000")
                time.sleep(0.2)
            self.until("/api/modes", lambda j: j["log"]["all"])
            self.until("/api/ota", lambda j: j["timer"])
        self.names()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        for p in self.runs:
            p.terminate()
        if self.runs[0].wait(10):
            self.bad.append("page_host: a check of its own failed")
        self.runs[1].wait(10)

    def real(self, *what):
        for q in what:
            status, said, _ = ask(self.ports[0], G, f"/mock/do?{q}")
            assert status == 200 and said in ("ok", "paired"), (q, said)

    def until(self, path, good):
        """The simulated radio goes on until the base station has read that much."""
        for _ in range(100):
            if good(ask(self.ports[0], G, path)[1]):
                return
            self.real("run=3000")
        raise AssertionError(f"{path} never got so far")

    def mock(self, *what):
        for q in what:
            assert ask(self.ports[1], O, f"/mock/{q}", "")[0] == 200, q

    def names(self):
        self.ids = []
        for port in self.ports:
            pair, laps, state = (ask(port, G, a)[1] for a in ("/api/pair", "/api/laps", "/api/state?since=0"))
            others = [t["id"] for t in pair["timers"] if t["id"] != pair["id"]]
            self.ids.append({"use": pair["id"] or "", "other": others[0] if others else "EEEEEEEE", "boot": (state.get("timer") or {}).get("boot", 0),
                             "area": laps["saved"]["area"], "newest": laps["saved"]["newest"] or 1})

    def use_other(self):
        for port in self.ports:
            pair = ask(port, G, "/api/pair")[1]
            other = next(t["id"] for t in pair["timers"] if t["id"] != pair["id"])
            assert ask(port, O, "/api/pair", f"do=use&id={other}")[0] == 200

    def same(self, state, *questions):
        for q in questions:
            how, path, body = (*q, None)[:3]
            got = [ask(p, how, path.format(**i), None if body is None else body.format(**i)) for p, i in zip(self.ports, self.ids)]
            wrong = differ(path, *got, self.ids)
            self.asked += 1
            if "-v" in sys.argv:
                print(f"{'DIFFERS' if wrong else 'same   '} {got[0][0]} {how} {path} {body or ''}   ({state})")
            self.bad += [f"{state}: {how} {path} {body or ''}: {w}" for w in wrong]


READ = [(G, "/api/state?since=0"), (G, "/api/state?since=0&wait=20&news=1"), (G, "/api/laps"), (G, "/api/modes"), (G, "/api/ota"), (G, "/api/timers"),
        (G, "/api/pair"), (G, "/api/splits"), (G, "/api/course"), (G, "/api/time"), (G, "/api/goggles"), (G, "/api/kept"), (G, "/api/station"), (G, "/api/address"), (G, "/api/nothing")]
ONE_TIMER = ["/api/laps", "/api/modes", "/api/ota", "/api/time", "/api/goggles"]   # only of the timer in use
CMDS = ["", "cmd=x", "cmd=stop", "cmd=start&by=5", "cmd=start&by=x", "cmd=slot", "cmd=slot&seat=9&on=1&mhz=5800&t=100", "cmd=slot&seat=1&on=1&mhz=5800&t=9000", "cmd=slot&seat=1&on=1&mhz=5800&t=100",
        "cmd=detect", "cmd=detect&mode=x", "cmd=detect&sens=9999", "cmd=calibrate", "cmd=calibrate&seat=9&step=fly", "cmd=find", "cmd=power&max_ma=9", "cmd=saving&rest_min=0"]


def two_timers():
    with Pair() as p:
        p.same("two timers", *READ, *((G, f"{a}?timer={{{who}}}") for a in ONE_TIMER for who in ("use", "other")), (G, "/api/laps?before=0"), (G, "/api/modes?before=0"),
               (G, "/api/state?since=0&timer={use}"), (G, "/api/state?since=0&timer={other}"), (G, "/api/state?since=0&timer={other}&wait=100&news=1"), (G, "/api/state?timer=FFFFFFFF"), (G, "/api/state?timer="))
        p.same("a command for one of two", *((O, "/api/cmd", f"cmd=stop{x}") for x in ("", "&timer={use}", "&timer={other}", "&timer=FFFFFFFF", "&timer=", "&timer=12")))
        p.same("what cannot be taken back", *((O, "/api/laps", x) for x in ("", "timer={use}", "clear={newest}", "clear={newest}&area={area}", "clear={newest}&timer={use}", "clear={newest}&area={area}&timer={other}")),
               *((O, "/api/ota", x) for x in ("action=x", "action=start", "action=start&timer={other}", "action=start&timer={use}", "action=cancel&timer={other}")),
               (O, "/api/goggles", "seat=0&timer={other}"), (O, "/api/time", "utc=1766620800000&timer={other}"), (O, "/api/splits", "boot={boot}&out=&timer={other}"), (O, "/api/splits", "boot={boot}&out=&timer={use}"), (O, "/api/splits", "boot=1&out=&timer={use}"),
               *((O, "/api/pair", f"do={do}{x}") for do in ("use", "guest") for x in ("", "&id=FFFFFFFF")), (O, "/api/pair", "do=guest&id={use}"), *((O, "/api/pair", f"do={do}&id=FFFFFFFF") for do in ("take", "stop")),
               *((O, "/api/pair", f"do=only{x}") for x in ("", "&on=x")), (O, "/api/pair", "do=only&on=1"), (G, "/api/pair"), (G, "/api/timers"), (O, "/api/pair", "do=only&on=0"), (G, "/api/pair"), (O, "/api/kept", ""), (O, "/api/kept?store=x", "a\tb"), (O, "/api/nothing", "x=1"))
        for take in ("do=take", "do=stop", "do=take&id={use}", "do=stop&id={use}"):   # one's own with nobody else there
            p.same("taking it back", (O, "/api/pair", take), (G, "/api/pair"))
        was = p.ids
        p.use_other()   # and what was meant for the one before
        p.until("/api/ota", lambda j: j["timer"])
        p.names()
        p.same("just after a change", (G, "/api/pair"), (G, "/api/ota"), (G, "/api/laps"))
        assert [i["use"] for i in p.ids] == [i["other"] for i in was]
        p.same("what was meant for the one before", (O, "/api/laps", "clear={newest}&area={area}&timer={other}"), (O, "/api/ota", "action=start&timer={other}"), (O, "/api/cmd", "cmd=stop&timer={other}"))
    return p


def commands():
    with Pair(1) as p:
        p.same("one timer", *READ, *((O, "/api/cmd", f"{x}{'&' if x else ''}timer={{use}}") for x in CMDS))
    return p


def searching():
    """A search for another timer: what it heard last of the one in use stays, and after a while that one counts as lost."""
    with Pair() as p:
        p.same("looking for a timer", (O, "/api/pair", "do=find"), (G, "/api/state?since=0"), (G, "/api/state?since=0&timer={use}"), (G, "/api/timers"), (G, "/api/laps"))
        up = [ask(port, G, "/api/state?since=0")[1]["link"]["up"] for port in p.ports]
        p.bad += [] if up == [True, True] else [f"looking for a timer: link.up is {up[0]} at first, in the mock {up[1]}"]
    return p


def unpaired():
    with Pair(0) as p:
        p.real("there=1&timer=0", "run=60000")
        p.names()
        p.same("unpaired", *READ, (O, "/api/cmd", "cmd=stop"), (O, "/api/cmd", "cmd=stop&timer=A1B2C3D4"), (O, "/api/laps", ""), (O, "/api/laps", "clear=1&area=1&timer=A1B2C3D4"), (O, "/api/ota", "action=start"))
    return p


def simulator():
    with Pair() as p:
        p.real("sim=1")
        p.mock("sim?on=1")
        p.same("the simulator", *(q for q in READ if "wait" not in q[1]), (O, "/api/cmd", "cmd=stop&timer={use}"), (O, "/api/laps", "clear={newest}&area={area}&timer={use}"), (O, "/api/ota", "action=start&timer={use}"), (O, "/api/pair", "do=find"))
    return p


def number():
    """A number for a second base station in the computer. The mock is gone after it moved: only the base station is asked then."""
    with Pair() as p:
        real, bad = p.ports[0], []
        address = lambda: ask(real, G, "/api/address")[1]
        p.same("the number", *((O, "/api/address", x) for x in ("", "number=", "number=0", "number=10", "number=x", "number=1")))
        p.real("sim=1")
        p.mock("sim?on=1")
        p.same("the number in the simulator", (O, "/api/address", "number=2"), (O, "/api/address", "number=1"))
        p.real("sim=0")
        p.mock("sim?on=0")
        p.same("the number while a timer is added", (O, "/api/pair", "do=find"), (O, "/api/address", "number=2"), (O, "/api/pair", "do=cancel"))
        # Something begins between the answer and the restart.
        said = ask(real, O, "/api/address", "number=2")
        p.real("sim=1", "run=1000")
        after = address()
        if not (said[1]["restarting"] and after["number"] == 1 and not after["restarting"] and "simulator" in (after["refused"] or "")):
            bad.append(f"refused after all: {said[1]}, then {after}")
        p.real("sim=0")
        p.same("a new number", (O, "/api/address", "number=2"))
        again = ask(real, O, "/api/address", "number=3")
        p.real("run=1000")
        after = address()
        if again[0] != 400 or (after["number"], after["address"], after["name"], after["refused"]) != (2, "192.168.72.1", "laptimer-2.local", None):
            bad.append(f"a new number: {again[1]}, then {after}")
        p.bad += bad
    return p


def a_friend_uses_mine():
    with Pair(1) as p:
        # The owner's asks again after half a minute if it missed the timer's word.
        guest = lambda on: p.until("/api/pair", lambda j: j["timers"][0]["guest"] and j["timers"][0]["guest"]["round"] == on)
        here = [*(q for q in READ if "wait" not in q[1]), *((O, "/api/cmd", f"cmd={c}&timer={{use}}") for c in ("stop", "start&delay=0", "find&on=1", "saving&rest_min=5", "x")),
                (O, "/api/ota", "action=start&timer={use}"), (O, "/api/laps", "clear={newest}&area={area}&timer={use}"), (O, "/api/pair", "do=forget&id={use}")]
        p.mock("pair?friend=owner")   # nobody else's can be used: it is not told of
        p.real("friend=use&timer=0")
        guest(False)
        p.mock("pair?guest=Alex")
        p.same("a friend uses it", *here)
        p.real("friend=start&timer=0")
        guest(True)
        p.mock("pair?guest=Alex&round=1")
        p.same("a friend's round", *here, (O, "/api/pair", "do=take&id={use}"), (G, "/api/pair"), (G, "/api/timers"))
        p.real("friend=stop&timer=0", "run=15000")
        p.until("/api/state?since=0", lambda j: j.get("link") and j["link"]["from_timer"]["loss"] is not None and j["link"]["to_timer"]["loss"] is not None)
        p.mock("pair?guest=")
        p.same("taken back after the round", (G, "/api/pair"), (G, "/api/timers"), (G, "/api/state?since=0"))
        p.real("friend=use&timer=0")
        guest(False)
        p.real("friend=start&timer=0")
        guest(True)
        p.mock("pair?guest=Alex&round=1")
        p.same("a friend's round is stopped", (O, "/api/pair", "do=stop&id={use}"))
        p.real("run=60000")
        time.sleep(3.2)
        p.same("taken back out of the round", (G, "/api/pair"), (G, "/api/timers"), (G, "/api/state?since=0"))
    return p


def a_friends_timer():
    with Pair(1) as p:
        p.real("there=1&timer=1", "friend=own&timer=1", "run=20000", "friend=off", "run=20000")
        p.mock("pair?friend=alone&find_s=60")
        p.same("a search", (O, "/api/pair", "do=find"))
        p.real("run=20000")
        time.sleep(2.2)   # the one in use counts as lost
        p.same("a friend has left one", (G, "/api/pair"), (G, "/api/timers"))
        for port in p.ports:
            free = next(o["id"] for o in ask(port, G, "/api/timers")[1]["others"])
            assert ask(port, O, "/api/pair", f"do=guest&id={free}")[0] == 200
        p.real("run=10000")
        time.sleep(2.2)
        p.names()
        p.same("a friend's in use", (G, "/api/pair"), (G, "/api/timers"), (G, "/api/state?since=0"), (G, "/api/laps"), (G, "/api/modes"), (O, "/api/laps", "clear=1&area=1&timer={use}"), (O, "/api/ota", "action=start&timer={use}"),
               *((O, "/api/cmd", f"cmd={c}&timer={{use}}") for c in ("power&max_ma=512", "saving&rest_min=5", "detect&mode=auto", "calibrate&seat=0&step=fly", "find&on=1", "find&on=0")),
               *((O, "/api/pair", f"do={do}&id={{use}}") for do in ("take", "stop", "name&name=Gate")))
        p.real("friend=on", "run=2000", "friend=take&timer=1", "run=20000")
        p.mock("pair?friend=taken")
        p.same("its owner took it back", (G, "/api/timers"), (G, "/api/state?since=0"))
    return p


def reading():
    """The 503 while it reads the timer's race after a restart: it names no timer."""
    with Pair(1) as p:
        p.real("restart=1")
        for _ in range(100):
            here = ask(p.ports[0], G, "/api/state?since=0")
            if here[0] == 503:
                break
            p.real("run=50")
        p.mock("station?restart=1&reading=2000")
        for _ in range(100):
            there = ask(p.ports[1], G, "/api/state?since=0")
            if there[0] == 503:
                break
            time.sleep(0.05)
        p.asked += 1
        p.bad += [f"reading: {w}" for w in differ("/api/state", here, there, p.ids)] + ([] if here[0] == 503 else ["no 503 after a restart"])
    return p


def timer_restarts():
    """The base station goes on numbering the passes over it, and keeps those it has; the timer's own numbers are from 1 again."""
    with Pair(1) as p:
        told = lambda port: ask(port, G, "/api/state?since=0")[1]
        real, mock = p.ports
        p.real("pass=0&timer=0", "run=5000", "pass=0&timer=0", "run=5000")
        now = told(mock)["timer"]["now"]
        p.mock(f"pass?seat=0&ms={now - 9000},{now - 1000}")
        said = []
        for port in p.ports:
            was = told(port)
            if port == real:
                p.real("boot=77&timer=0", "run=3000", "pass=0&timer=0", "run=3000")
            else:
                assert ask(port, O, "/api/cmd", "cmd=restart")[0] == 200
            for k in range(150):
                j = told(port)
                new = [x for x in j.get("passes", []) if x["boot"] != was["timer"]["boot"]]
                if new:
                    break
                if port == mock and k > 80 and j.get("timer") and j["timer"]["boot"] != was["timer"]["boot"] and j["link"]["up"]:
                    p.mock(f"pass?seat=0&ms={j['timer']['now']}")
                time.sleep(0.1)
            else:
                raise AssertionError("no pass after the timer's restart")
            old = [x["n"] for x in j["passes"] if x["boot"] == was["timer"]["boot"]]   # and one that came before the restart was done
            said.append({"the same `run`": j["run"] == was["run"], "keeps the passes before": old[:len(was["passes"])] == [x["n"] for x in was["passes"]],
                         "the next number": new[0]["n"] - old[-1], "the timer's own number": new[0]["id"]})
        p.asked += 1
        p.bad += [f"the timer restarted: {k}: {said[0][k]}, in the mock {said[1][k]}" for k in said[0] if said[0][k] != said[1][k]]
    return p


def doubted():
    """A pass that the timer is not sure of, and one that it is."""
    with Pair(1) as p:
        told = lambda port: ask(port, G, "/api/state?since=0")[1]
        real, mock = p.ports
        p.real("pass=0&timer=0", "run=5000", "pass=0&timer=0&doubt=1", "run=5000")
        now = told(mock)["timer"]["now"]
        p.mock("pass?forget=1", f"pass?seat=0&ms={now - 9000}", f"pass?seat=0&ms={now - 1000}&doubt=1")
        said = [[{k: v for k, v in x.items() if k in ("seat", "peak", "doubt")} for x in told(port)["passes"] if x["ms"] in (now - 9000, now - 1000) or port == real] for port in p.ports]
        p.asked += 1
        p.bad += [] if said[0] == said[1] and len(said[0]) == 2 else [f"a doubted pass: {said[0]}, in the mock {said[1]}"]
    return p


if __name__ == "__main__":
    bad, asked = [], 0
    for run in (two_timers, commands, searching, unpaired, simulator, number, a_friend_uses_mine, a_friends_timer, reading, timer_restarts, doubted):
        try:
            p = run()
            bad, asked = bad + p.bad, asked + p.asked
        except (AssertionError, LookupError, OSError, StopIteration, TypeError) as e:   # so far off that the questions cannot be asked
            bad.append(f"{run.__name__}: stopped: {e!r}")
    print("\n".join(bad + [f"mock server: {asked} questions, {len(bad)} answered otherwise than the base station"]))
    sys.exit(1 if bad else 0)
