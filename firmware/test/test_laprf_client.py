"""Interoperate with the unchanged RotorHazard LapRF protocol client.

Set LAPRF_REFERENCE to the third-party LapRF-Interface checkout (or directly
to its custom_plugins/interface_laprf directory). The test runs the real
portable firmware endpoint (test/laprf_client_harness.cpp; test/run.sh
passes its build in LAPRF_HARNESS) and uses the external client for packet
encoding, unescaping, CRC validation, and response decoding. No device is
opened.
"""
import importlib
import os
import struct
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


def harness_executable(directory):
    """The endpoint harness: the one test/run.sh built, else built here."""
    built = os.environ.get("LAPRF_HARNESS")
    if built:
        return Path(built)
    executable = Path(directory) / "laprf_client_harness"
    subprocess.run([
        os.environ.get("CXX", "g++"), "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
        "-I", str(ROOT / "src"), str(ROOT / "src/laprf_usb.cpp"),
        str(ROOT / "test/laprf_client_harness.cpp"), "-o", str(executable),
    ], check=True)
    return executable


def reference_module():
    configured = os.environ.get("LAPRF_REFERENCE")
    if not configured:
        raise unittest.SkipTest("set LAPRF_REFERENCE to the unchanged RotorHazard LapRF-Interface checkout")
    ref = Path(configured).expanduser().resolve()
    candidates = [ref, ref / "custom_plugins/interface_laprf"]
    module_dir = next((candidate for candidate in candidates
                       if (candidate / "laprf_protocol.py").is_file()), None)
    if module_dir is None:
        raise RuntimeError(f"laprf_protocol.py not found under LAPRF_REFERENCE={ref}")
    sys.path.insert(0, str(module_dir))
    sys.dont_write_bytecode = True
    return importlib.import_module("laprf_protocol")


class FirmwareHarness:
    def __init__(self, executable):
        self.process = subprocess.Popen(
            [str(executable)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            text=True, bufsize=1)

    def command(self, command):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()
        events = []
        while True:
            line = self.process.stdout.readline()
            if not line:
                raise RuntimeError("LapRF firmware harness exited unexpectedly")
            line = line.strip()
            if line == "END":
                return events
            if line == "ERR":
                raise AssertionError(f"invalid harness command: {command}")
            if line:
                events.append(line)

    def feed(self, now_us, packet):
        return self.command(f"feed {now_us} {bytes(packet).hex(' ')}")

    @staticmethod
    def tx_bytes(events):
        return b"".join(bytes.fromhex(line[3:]) for line in events
                        if line.startswith("TX "))

    def close(self):
        if self.process.poll() is None:
            self.process.stdin.close()
            self.process.wait(timeout=5)
        self.process.stdout.close()


class LapRFClientInteropTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.laprf = reference_module()
        cls.tempdir = tempfile.TemporaryDirectory(prefix="laprf-client-harness-")
        cls.executable = harness_executable(cls.tempdir.name)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tempdir"):
            cls.tempdir.cleanup()

    def setUp(self):
        self.device = FirmwareHarness(self.executable)
        self.addCleanup(self.device.close)

    def frame(self, record_type, writer):
        encoder = self.laprf.Encoder(record_type)
        writer(encoder)
        return encoder.finish()

    def feed_and_decode(self, packet, now_us=0):
        events = self.device.feed(now_us, packet)
        return events, self.laprf.decode(FirmwareHarness.tx_bytes(events))

    def test_configuration_requests_and_slot_update(self):
        lp = self.laprf
        # These are the same request encoders used by RotorHazard at connect.
        events, replies = self.feed_and_decode(lp.encode_get_min_lap_time_record())
        minimum = [record for record in replies if isinstance(record, lp.SettingsEvent)]
        self.assertEqual(len(minimum), 1)
        self.assertGreater(minimum[0].min_lap_time, 0)

        events, replies = self.feed_and_decode(lp.encode_get_rf_setup_record())
        setup = [record for record in replies if isinstance(record, lp.RFSetupEvent)]
        self.assertEqual(len(setup), 8, events)
        self.assertEqual([record.slot_index for record in setup], list(range(1, 9)))
        self.assertTrue(all(record.is_valid() for record in setup))
        self.assertTrue(all(record.enabled for record in setup))

        ping_value = 17.25
        ping = self.frame(
            lp.RecordType.PING,
            lambda encoder: encoder.encode_f32_field(lp.PingField.PING, ping_value))
        _, replies = self.feed_and_decode(ping)
        ping_replies = [record for record in replies if isinstance(record, lp.PingEvent)]
        self.assertEqual(len(ping_replies), 1)
        self.assertEqual(ping_replies[0].ping, ping_value)

        # Exercise host-to-device field parsing and the radio-frequency callback.
        requested = 5800
        config = lp.encode_set_rf_setup_record(
            3, True, 2, 4, requested, 51, 812.5)
        changes = self.device.feed(1, config)
        frequency_events = [line for line in changes if line.startswith("F ")]
        self.assertEqual(len(frequency_events), 1, changes)
        frequencies = [int(value) for value in frequency_events[0].split()[1:]]
        self.assertEqual(len(frequencies), 8)
        self.assertEqual(frequencies[2], requested)

    def test_custom_frequency_and_disabled_seat(self):
        lp = self.laprf
        # The real client uses zero band/channel for a custom MHz setting,
        # and sends zero MHz when disabling a seat.
        packet = lp.encode_set_rf_setup_record(1, True, 0, 0, 5800, 59, 800.0)
        events, replies = self.feed_and_decode(packet, now_us=1000)
        configured = [r for r in replies if isinstance(r, lp.RFSetupEvent)]
        self.assertEqual(len(configured), 1, events)
        self.assertTrue(configured[0].enabled)
        self.assertEqual((configured[0].band, configured[0].channel,
                          configured[0].frequency), (0, 0, 5800))
        self.assertIn("F 5800 5695 5732 5769 5806 5843 5880 5917", events)

        packet = lp.encode_set_rf_setup_record(1, False, 0, 0, 0, 59, 800.0)
        events, replies = self.feed_and_decode(packet, now_us=2000)
        configured = [r for r in replies if isinstance(r, lp.RFSetupEvent)]
        self.assertEqual(len(configured), 1)
        self.assertFalse(configured[0].enabled)
        self.assertEqual(configured[0].frequency, 0)
        self.assertIn("F 0 5695 5732 5769 5806 5843 5880 5917", events)

        # Zero cannot become a tuned frequency; reject the entire write.
        packet = lp.encode_set_rf_setup_record(1, True, 0, 0, 0, 59, 800.0)
        events = self.device.feed(3000, packet)
        self.assertFalse(any(line.startswith("F ") for line in events))
        _, replies = self.feed_and_decode(lp.encode_get_rf_setup_record(1), 4000)
        configured = [r for r in replies if isinstance(r, lp.RFSetupEvent)]
        self.assertEqual(len(configured), 1)
        self.assertFalse(configured[0].enabled)
        self.assertEqual(configured[0].frequency, 0)

    def test_time_sync_and_escaped_passing_record(self):
        lp = self.laprf
        epoch_ms = 1_700_000_000_000
        set_time = self.frame(
            lp.RecordType.TIME,
            lambda encoder: encoder.encode_u64_field(lp.TimeField.RTC_TIME, epoch_ms))
        self.device.feed(100_000, set_time)
        self.device.feed(100_001, lp.encode_set_rf_setup_record(1, True, 2, 1, 5658, 59, 800.0))

        get_time = lp.encode_get_rtc_time_record()
        _, replies = self.feed_and_decode(get_time, now_us=120_000)
        time_records = [record for record in replies if isinstance(record, lp.TimeEvent)]
        self.assertEqual(len(time_records), 1)
        self.assertTrue(time_records[0].is_valid())
        self.assertEqual(time_records[0].rtc_time, epoch_ms * 1000 + 20_000)

        # Use tag values that contain all three reserved framing octets after
        # little-endian packing; RotorHazard's unchanged decoder must unescape
        # the production firmware's emitted pass correctly.
        decoder_id = 6052698  # 0x005c5b5a, bytes 5a 5b 5c 00
        self.device.command(f"decoder {decoder_id}")
        start = self.frame(
            lp.RecordType.STATE_CONTROL,
            lambda encoder: encoder.encode_u8_field(lp.StateControlField.RACE_STATE, 1))
        self.device.feed(120_001, start)
        emitted = []
        for slot, rssi, timestamp in [
            (0, 150, 210_000), (0, 225, 220_000),
            (0, 225, 240_000), (0, 150, 250_000),
        ]:
            emitted.extend(self.device.command(f"sample {slot} {rssi} {timestamp}"))

        # Tick on the event time so the returned record can be checked through
        # the independent parser, including CRC, escaped bytes, and RTC units.
        emitted.extend(self.device.command("tick 250000"))
        passes = [record for record in lp.decode(FirmwareHarness.tx_bytes(emitted))
                  if isinstance(record, lp.PassingEvent)]
        self.assertEqual(len(passes), 1, emitted)
        passing = passes[0]
        self.assertTrue(passing.is_valid())
        self.assertEqual(passing.slot_index, 1)
        self.assertEqual(passing.rtc_time, epoch_ms * 1000 + 130_000)
        self.assertEqual(passing.decoder_id, decoder_id)
        self.assertEqual(passing.passing_number, 1)
        self.assertEqual(passing.peak_height, 900)

        # The complete status shape is accepted by the external client's
        # strict validator. Voltage zero means unavailable, not a measurement.
        status_interval = lp.encode_set_status_interval_record(20)
        self.device.feed(260_000, status_interval)
        status_events = self.device.command("tick 280000")
        statuses = [record for record in lp.decode(FirmwareHarness.tx_bytes(status_events))
                    if isinstance(record, lp.StatusEvent)]
        self.assertEqual(len(statuses), 1, status_events)
        status = statuses[0]
        self.assertTrue(all(isinstance(value, float) for value in status.last_rssi))
        self.assertTrue(status.is_valid())
        self.assertEqual(status.input_voltage, 0)
        self.assertEqual(status.flags, 0)
        self.assertEqual(status.last_rssi[0], 600.0)
        self.assertTrue(all(value == 0.0 for value in status.last_rssi[1:]))
        self.assertEqual(status.detection_count, 1)

        stale_events = self.device.command("tick 400000")
        stale = [record for record in lp.decode(FirmwareHarness.tx_bytes(stale_events))
                 if isinstance(record, lp.StatusEvent)]
        self.assertEqual(len(stale), 1, stale_events)
        self.assertTrue(all(value == 0.0 for value in stale[0].last_rssi))
        self.assertEqual(stale[0].detection_count, 1)

    def test_listening_client_receives_status_without_handshake(self):
        # The official USB demo opens and listens: no packet may be required
        # to make this first complete telemetry record appear.
        events = self.device.command("tick 1000000")
        replies = self.laprf.decode(FirmwareHarness.tx_bytes(events))
        status = [r for r in replies if isinstance(r, self.laprf.StatusEvent)]
        self.assertEqual(len(status), 1)
        self.assertTrue(status[0].is_valid())
        self.assertEqual(status[0].gate_state, 1)
        self.assertEqual(status[0].flags, 0)

    def test_laprf_scale_f4_and_disabled_out_of_range_channel(self):
        lp = self.laprf
        packet = lp.encode_set_rf_setup_record(1, True, 1, 4, 5800, 59, 2000.0)
        events, replies = self.feed_and_decode(packet, 1000)
        setup = [r for r in replies if isinstance(r, lp.RFSetupEvent)]
        self.assertEqual(len(setup), 1)
        self.assertEqual((setup[0].frequency, setup[0].threshold), (5800, 2000.0))
        self.assertTrue(any(line.startswith("F 5800 ") for line in events))
        # A disabled E8 must not invalidate another seat's F4 configuration.
        packet = lp.encode_set_rf_setup_record(2, False, 3, 8, 5945, 59, 2000.0)
        _, replies = self.feed_and_decode(packet, 2000)
        setup = [r for r in replies if isinstance(r, lp.RFSetupEvent)]
        self.assertEqual(len(setup), 1)
        self.assertFalse(setup[0].enabled)
        self.assertEqual(setup[0].frequency, 5945)

    def test_practice_detects_passes_without_start_and_after_stop(self):
        lp = self.laprf
        self.device.feed(1000, lp.encode_set_rf_setup_record(1, True, 2, 1, 5658, 59, 800.0))
        def cross(base):
            events = []
            for raw, delta in [(150, 0), (225, 10000), (225, 30000), (150, 40000)]:
                events += self.device.command(f"sample 0 {raw} {base + delta}")
            return [r for r in lp.decode(FirmwareHarness.tx_bytes(events))
                    if isinstance(r, lp.PassingEvent)]
        first = cross(200000)
        self.assertEqual([r.passing_number for r in first], [1])
        self.device.feed(300000, lp.encode_set_state_record(0))
        second = cross(1400000)
        self.assertEqual([r.passing_number for r in second], [2])
        self.device.feed(1500000, lp.encode_set_state_record(2))
        third = cross(2600000)
        self.assertEqual([r.passing_number for r in third], [3])
        self.assertTrue(all(r.is_valid() for r in first + second + third))

    def test_microsecond_clock_input_is_not_multiplied_by_1000(self):
        lp = self.laprf
        epoch_us = 1700000000000000
        packet = (lp.Encoder(lp.RecordType.TIME)
                  .encode_u64_field(lp.TimeField.RTC_TIME, epoch_us).finish())
        self.device.feed(1000, packet)
        _, replies = self.feed_and_decode(lp.encode_get_rtc_time_record(), 2000)
        times = [r for r in replies if isinstance(r, lp.TimeEvent)]
        self.assertEqual(len(times), 1)
        self.assertEqual(times[0].rtc_time, epoch_us + 1000)
        self.assertEqual(times[0].time_rtc_time, epoch_us + 1000)
        self.assertTrue(times[0].is_valid())

    def test_descriptor_identifies_our_firmware_and_protocol(self):
        lp = self.laprf
        events = self.device.feed(1000, lp.Encoder(lp.RecordType.DESCRIPTOR).finish())
        buffers = lp._split_records(FirmwareHarness.tx_bytes(events))
        self.assertEqual(len(buffers), 1)
        decoder = lp.Decoder(buffers[0])
        self.assertEqual(decoder.rec_type, lp.RecordType.DESCRIPTOR)
        raw = buffers[0]
        fields = {}
        pos = 7
        while pos < len(raw) - 1:
            tag, length = raw[pos:pos+2]
            fields[tag] = bytes(raw[pos+2:pos+2+length])
            pos += 2 + length
        self.assertEqual(struct.unpack("<I", fields[0x20])[0], 0x01020302)
        self.assertEqual(fields[0x21], b"\x01")

    def test_requested_rssi_statistics_contain_actual_samples(self):
        lp = self.laprf
        packet = (lp.Encoder(lp.RecordType.RSSI).encode_u8_field(0x24, 1)
                  .encode_u32_field(0x25, 100).finish())
        self.device.feed(1000, packet)
        for raw, timestamp in [(100, 20000), (200, 40000), (300, 60000)]:
            self.device.command(f"sample 0 {raw} {timestamp}")
        events = self.device.command("tick 101000")
        records = []
        # The external library checks framing/CRC; its public event decoder
        # does not implement DA01, so inspect those public TLVs separately.
        for raw_record in lp._split_records(FirmwareHarness.tx_bytes(events)):
            decoder = lp.Decoder(raw_record)
            if decoder.rec_type != lp.RecordType.RSSI:
                continue
            fields = {}
            pos = 7
            while pos < len(raw_record) - 1:
                tag, length = raw_record[pos:pos+2]
                fields[tag] = bytes(raw_record[pos+2:pos+2+length])
                pos += 2 + length
            if fields.get(1) == b"\x01":
                records.append(fields)
        self.assertEqual(len(records), 1)
        record = records[0]
        self.assertEqual(struct.unpack("<f", record[0x20])[0], 400.0)
        self.assertEqual(struct.unpack("<f", record[0x21])[0], 1200.0)
        self.assertEqual(struct.unpack("<f", record[0x22])[0], 800.0)
        self.assertEqual(struct.unpack("<I", record[0x07])[0], 3)
        self.assertEqual(struct.unpack("<I", record[0x23])[0], 3)


if __name__ == "__main__":
    unittest.main()
