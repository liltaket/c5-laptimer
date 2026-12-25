"""host/gate_bridge.py: which pages may send the base station something, and what of its answers is passed on."""
import os
import sys
import types
import unittest

sys.modules.setdefault("serial", types.SimpleNamespace(Serial=None, SerialException=OSError))   # not needed here
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "host"))
import gate_bridge  # noqa: E402


class OwnPage(unittest.TestCase):
    def test_ours(self):
        for host in ("localhost:8080", "127.0.0.1:8080", "[::1]:8080", "[::1]", "LocalHost:8080", "localhost",
                     "192.168.1.5:8080", "macbook.local:8080", "macbook:8080"):   # --listen 0.0.0.0:8080
            self.assertTrue(gate_bridge.own_page(f"http://{host}", host), host)
        self.assertTrue(gate_bridge.own_page(None, "localhost:8080"))   # not a browser

    def test_others(self):
        for origin, host in (("https://evil.example", "localhost:8080"), ("http://localhost:9000", "localhost:8080"),
                             ("null", "localhost:8080"), ("http://localhost:8080", None),
                             ("http://evil.example:8080", "evil.example:8080"),       # its name points here
                             ("http://localhost.evil.example", "localhost.evil.example"),
                             ("http://1.2.3.4.evil.example", "1.2.3.4.evil.example"), ("http://.local", ".local"),
                             ("http://192.168.1.6:80", "192.168.1.5:80"), ("http://:80", ":80")):
            self.assertFalse(gate_bridge.own_page(origin, host), origin)


class Port:
    """The base station's port: what comes in each second after a request, a second at a time."""

    def __init__(self, *answers):
        self.answers, self.coming, self.waiting, self.now = list(answers), [], b"", 0.0

    def write(self, line):
        self.coming += self.answers.pop(0)

    def reset_input_buffer(self):
        self.waiting = b""

    def second(self):
        self.now += 1.0
        self.waiting += self.coming.pop(0) if self.coming else b""

    def readline(self):
        if b"\n" not in self.waiting:
            self.second()
        end = self.waiting.find(b"\n") + 1 or len(self.waiting)
        got, self.waiting = self.waiting[:end], self.waiting[end:]
        return got


class Answers(unittest.TestCase):
    def station(self, *answers):
        station, port = gate_bridge.Station("a port"), Port(*answers)
        station.link = port
        clock = types.SimpleNamespace(time=lambda: port.now, sleep=lambda s: port.second())
        real, gate_bridge.time = gate_bridge.time, clock
        self.addCleanup(setattr, gate_bridge, "time", real)
        return station

    def test_whole(self):
        self.assertEqual(self.station([b'# a word\n@200 {"ok":true}\n']).request("GET /api/state"), (200, '{"ok":true}'))

    def test_in_parts(self):
        self.assertEqual(self.station([b'@200 {"ok"', b':true}\n']).request("GET /api/state"), (200, '{"ok":true}'))

    def test_half(self):
        self.assertEqual(self.station([b'@200 {"ok"']).request("GET /api/state")[0], 504)

    def test_rest_of_a_half_one(self):
        """What comes before the next request is not its answer."""
        for late in (b':true}\n', b':true}\n@200 {"old":1}\n'):
            station = self.station([b'@200 {"ok"', b"", late], [b'@200 {"new":1}\n'])
            self.assertEqual(station.request("GET /api/state")[0], 504)
            self.assertEqual(station.request("GET /api/laps"), (200, '{"new":1}'))


if __name__ == "__main__":
    unittest.main()
