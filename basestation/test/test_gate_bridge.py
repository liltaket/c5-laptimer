"""host/gate_bridge.py: which pages may send the base station something."""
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


if __name__ == "__main__":
    unittest.main()
