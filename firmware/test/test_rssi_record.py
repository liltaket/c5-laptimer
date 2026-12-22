"""tools/rssi_record.py and pass_replay against the timer's own LapRF core
(laprf_client_harness.cpp): simulated laps through the core's signal stream
into a recording, and from it through the pass finder. test/run.sh builds
both programs and names them in LAPRF_HARNESS and PASS_REPLAY."""
import _thread
import io
import math
import os
import socket
import subprocess
import sys
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import rssi_record  # noqa: E402

STATE = {"via": "timer", "slots": [{"on": True, "mhz": 5658, "t": 3200}] + [{"on": False, "mhz": 0, "t": 0}] * 7}
LAPS = 6
LAP_S = 4


class Core:
    def __init__(self):
        # LiveTime mode, as on the timer (timing.cpp).
        self.process = subprocess.Popen([os.environ["LAPRF_HARNESS"], "--livetime"], stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, text=True, bufsize=1)

    def __call__(self, command):
        self.process.stdin.write(command + "\n")
        out = b""
        for line in self.process.stdout:
            line = line.strip()
            if line == "END":
                return out
            if line == "ERR":
                raise AssertionError(command)
            if line.startswith("TX "):
                out += bytes.fromhex(line[3:])
        raise AssertionError("the harness ended")

    def close(self):
        self.process.stdin.close()
        self.process.wait(timeout=5)
        self.process.stdout.close()


def level(t):
    """The scan's reading at t: the gate at 6 s and every LAP_S from there."""
    db = 7.0
    for lap in range(LAPS + 1):
        distance = math.hypot(1, 15 * (t - 6 - lap * LAP_S))
        db = max(db, 42 - 20 * math.log10(distance))
    return round(db * 16)


def fly():
    """A recording of a calibration and LAPS laps, 1 ms a reading."""
    core, text = Core(), io.StringIO()
    recording = rssi_record.Recording(text)
    recording.seats(STATE)
    core("feed 0 " + rssi_record.stream_request(True).hex(" "))
    notes = {1000: "fly", 8000: f"{LAPS} laps", 8000 + LAPS * LAP_S * 1000: "0 parked"}
    try:
        for ms in range(1, 10000 + LAPS * LAP_S * 1000):
            if ms in notes:
                recording.note(notes[ms], ms * 1000)
            sent = core(f"sample 0 {level(ms / 1000)} {ms * 1000}") + core(f"tick {ms * 1000}")
            # The network delays the points by 0 to 8 ms.
            recording.feed(sent, ms * 1000 + ms * 7919 % 8000)
    finally:
        core.close()
    return recording, text.getvalue()


def replay(text, *options):
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "laps.txt"
        path.write_text(text)
        return subprocess.run([os.environ["PASS_REPLAY"], str(path), *options], capture_output=True, text=True)


class Record(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.recording, cls.text = fly()

    def test_every_reading_is_counted(self):
        points = [line.split() for line in self.text.splitlines() if line.startswith("rssi ")]
        total = 10000 + LAPS * LAP_S * 1000
        self.assertEqual(self.recording.decoder.bad, 0)
        self.assertAlmostEqual(len(points), total / 20, delta=total / 20 * 0.06)
        self.assertAlmostEqual(sum(int(p[6]) for p in points), total, delta=25)
        self.assertAlmostEqual(max(float(p[4]) for p in points), 42 * 64, delta=8)

    def test_the_timers_own_passes_are_kept(self):
        # Every gate pass is over the core's start threshold, the fly-through too.
        passes = [line.split() for line in self.text.splitlines() if line.startswith("pass ")]
        self.assertEqual(self.recording.passes, {1: LAPS + 1})
        for lap, (_, _, seat, timer_us, peak) in enumerate(passes):
            self.assertEqual(seat, "1")
            self.assertAlmostEqual(int(timer_us) / 1e6, 6 + lap * LAP_S, delta=0.01)
            self.assertAlmostEqual(int(peak), 42 * 64, delta=8)

    def test_replay_finds_the_laps(self):
        out = replay(self.text)
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertIn(f"seat 1: found {LAPS}, expected {LAPS}", out.stdout)
        self.assertIn(f"the timer itself {LAPS},", out.stdout)
        self.assertIn("missed 0 extra 0", out.stdout)
        laps = [line.split("lap")[1].split()[0] for line in out.stdout.splitlines() if " lap " in line]
        laps = [float(lap) for lap in laps if lap != "-"]
        self.assertEqual(len(laps), LAPS - 1)
        for lap in laps:
            self.assertAlmostEqual(lap, LAP_S, delta=0.015)

    def test_replay_shows_what_a_bad_setting_misses(self):
        # The laps' expected count off by one must show as an error.
        out = replay(self.text.replace(f"{LAPS} laps", f"{LAPS + 1} laps"))
        self.assertIn("missed 1 extra 0", out.stdout)

    def test_sweep(self):
        out = replay(self.text, "--sweep")
        self.assertEqual(out.returncode, 0, out.stderr)
        # Every setting that is not next to the peak finds the laps: Tuned's own column first.
        row = next(line for line in out.stdout.splitlines() if line.strip().startswith("10 dB"))
        self.assertEqual(row.split()[2:], ["0+0"] * 10)

    def test_replay_refuses_a_damaged_recording(self):
        self.assertEqual(replay("something else\n").returncode, 1)
        self.assertEqual(replay(self.text + "rssi 12").returncode, 1)
        self.assertEqual(replay(rssi_record.HEADER + "\n").returncode, 1)

    def test_a_damaged_message_is_counted_not_stored(self):
        text = io.StringIO()
        recording = rssi_record.Recording(text)
        message = bytearray(rssi_record.stream_request(True))
        message[-2] ^= 1
        recording.feed(bytes(message), 0)
        self.assertEqual(recording.decoder.bad, 1)
        self.assertIsNone(recording.streaming)


class Connection(unittest.TestCase):
    """The network loop against the core behind a real socket."""

    def serve(self, connections):
        """Answers `connections` clients in turn, closing all but the last after 0.3 s."""
        core = Core()
        self.addCleanup(core.close)
        listener = socket.create_server(("127.0.0.1", 0))
        self.addCleanup(listener.close)
        self.stream_off = threading.Event()

        def run():
            ms = 0
            for i in range(connections):
                client, _ = listener.accept()
                client.settimeout(0.005)
                end = ms + 300 if i < connections - 1 else None
                with client:
                    while end is None or ms < end:
                        try:
                            data = client.recv(256)
                            if not data:
                                break
                            answer = core(f"feed {ms * 1000} {data.hex(' ')}")
                            if data == rssi_record.stream_request(False):
                                self.stream_off.set()
                        except socket.timeout:
                            answer = b""
                        for _ in range(5):
                            ms += 1
                            answer += core(f"sample 0 200 {ms * 1000}") + core(f"tick {ms * 1000}")
                        if answer:
                            client.sendall(answer)

        thread = threading.Thread(target=run, daemon=True)
        thread.start()
        self.addCleanup(thread.join, 5)
        return listener.getsockname()[1]

    def record(self, port, enough):
        """Records until enough(text), then as Ctrl-C."""
        text = io.StringIO()
        recording = rssi_record.Recording(text)
        feed = recording.feed

        def feed_until(data, now_us):
            found = feed(data, now_us)
            if enough(text.getvalue()) and recording.streaming is not False and not self.stream_off.is_set():
                if not getattr(self, "interrupted", False):
                    self.interrupted = True
                    raise KeyboardInterrupt
            return found

        recording.feed = feed_until
        # Without the signal it waits for, the loop would go on forever.
        limit = threading.Timer(15, _thread.interrupt_main)
        limit.start()
        self.addCleanup(limit.cancel)
        with mock.patch("builtins.print"):
            stopped = rssi_record.record("127.0.0.1", port, recording, None)
        self.assertTrue(limit.is_alive(), "no signal in 15 s")
        return stopped, text.getvalue()

    def test_the_stream_is_turned_off_again(self):
        stopped, text = self.record(self.serve(1), lambda t: t.count("rssi ") > 5)
        self.assertTrue(stopped)
        self.assertTrue(self.stream_off.is_set())
        self.assertNotIn("gap", text)

    def test_a_lost_connection_is_marked_and_made_again(self):
        stopped, text = self.record(self.serve(2), lambda t: "gap" in t and t.split("gap")[1].count("rssi ") > 5)
        self.assertTrue(stopped)
        self.assertEqual(text.count("gap "), 1)


if __name__ == "__main__":
    unittest.main()
