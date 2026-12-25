#!/usr/bin/env python3
"""Serves the base station's page on this computer, from a base station on USB.

    python3 gate_bridge.py [--port /dev/cu.usbmodemXXXX] [--listen 127.0.0.1:8080]

then open http://localhost:8080. By default it listens on both loopback
addresses, as a browser may try either for localhost. The page's API calls
go to the base station as one line each over USB (station/src/main.cpp); its
answers come back as they are. Needs pyserial. Without --port it takes the
only USB modem port.
"""
import argparse
import glob
import http.server
import os
import socket
import sys
import threading
import time

import serial

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "firmware", "tools"))
import page_join  # noqa: E402


def own_page(origin, host):
    """Whether a POST comes from this page, or no browser: the rule of
    firmware/src/origin.h, which has the why. host must be a name that nobody
    can own on the internet, as a site can point its own name here."""
    if not origin:
        return True
    name = (host or "").split(":", 1)[0].lower()
    ours = (host or "").startswith("[") or (name and (not name.strip("0123456789.") or "." not in name or
                                                      (name.endswith(".local") and len(name) > 6)))
    return bool(ours) and origin.lower() == f"http://{host}".lower()


class Station:
    """One request at a time over the USB serial port."""

    def __init__(self, port):
        self.port = port
        self.lock = threading.Lock()
        self.link = None
        self.behind = False   # an answer never came whole: its rest may still come

    def _open(self):
        if self.link is None:
            self.link = serial.Serial(self.port, 115200, timeout=1.0)
            time.sleep(0.2)
            self.link.reset_input_buffer()
        elif self.behind:
            time.sleep(0.2)
            self.link.reset_input_buffer()
        self.behind = False
        return self.link

    def request(self, line):
        with self.lock:
            try:
                link = self._open()
                link.write(line.encode() + b"\n")
                deadline = time.time() + 2.0
                part = b""
                while time.time() < deadline:
                    part += link.readline()   # what has come within a second, also half a line
                    if not part.endswith(b"\n"):
                        continue
                    got, part = part.decode(errors="replace").rstrip("\r\n"), b""
                    if got.startswith("@"):
                        status, _, body = got[1:].partition(" ")
                        return int(status), body
                    if got.startswith("#"):
                        print("station:", got[1:].strip(), file=sys.stderr)
                self.behind = True
                return 504, '{"ok":false,"error":"the base station did not answer"}'
            except (OSError, serial.SerialException) as e:
                if self.link is not None:
                    self.link.close()
                self.link = None
                return 502, '{"ok":false,"error":"base station: %s"}' % str(e).replace('"', "'")


def handler(station):
    class Handler(http.server.BaseHTTPRequestHandler):
        def _send(self, status, body, kind="application/json"):
            data = body.encode() if isinstance(body, str) else body
            self.send_response(status)
            self.send_header("Content-Type", kind)
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            if self.path.split("?", 1)[0] in ("/", "/index.html"):   # the page takes ?mode=race
                return self._send(200, page_join.join(), "text/html; charset=utf-8")
            if self.path.startswith("/api/"):
                return self._send(*station.request("GET " + self.path))
            self._send(404, '{"ok":false,"error":"not found"}')

        def do_POST(self):
            size = int(self.headers.get("Content-Length") or 0)
            body = self.rfile.read(size).decode(errors="replace") if size else ""
            if "\n" in body or "\r" in body or " " in self.path:
                return self._send(400, '{"ok":false,"error":"bad request"}')
            if not own_page(self.headers.get("Origin"), self.headers.get("Host")):
                return self._send(403, '{"ok":false,"error":"sent by a page of another site"}')
            self._send(*station.request(f"POST {self.path} {body}".rstrip()))

        def log_message(self, fmt, *args):
            pass

    return Handler


class IPv6Server(http.server.ThreadingHTTPServer):
    address_family = socket.AF_INET6


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--port", help="the base station's USB serial port")
    ap.add_argument("--listen", help="address:port to serve the page on (default: localhost:8080)")
    args = ap.parse_args()
    port = args.port
    if not port:
        ports = sorted(glob.glob("/dev/cu.usbmodem*") + glob.glob("/dev/ttyACM*"))
        if len(ports) != 1:
            sys.exit(f"give --port: found {ports or 'no USB modem ports'}")
        port = ports[0]
    if args.listen:
        host, _, listen_port = args.listen.rpartition(":")
        serve = handler(Station(port))
        servers = [http.server.ThreadingHTTPServer((host or "127.0.0.1", int(listen_port)), serve)]
        url = f"http://{host or '127.0.0.1'}:{listen_port}"
    else:
        serve = handler(Station(port))
        servers = [http.server.ThreadingHTTPServer(("127.0.0.1", 8080), serve)]
        if socket.has_ipv6:
            servers.append(IPv6Server(("::1", 8080), serve))
        url = "http://localhost:8080"
    print(f"base station on {port}: open {url}", file=sys.stderr)
    for extra in servers[1:]:
        threading.Thread(target=extra.serve_forever, daemon=True).start()
    servers[0].serve_forever()


if __name__ == "__main__":
    main()
