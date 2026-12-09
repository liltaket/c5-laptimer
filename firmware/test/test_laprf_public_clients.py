"""Compile unchanged ImmersionRC and FPVTrackside clients as independent oracles.

Requires LAPRF_REFERENCE, LAPRF_CSHARP_REFERENCE, LAPRF_TRACKSIDE_REFERENCE,
and dotnet on PATH (or LAPRF_DOTNET). No device or network listener is opened.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET

from test_laprf_client import FirmwareHarness, ROOT, reference_module


class PublicClientsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lp = reference_module()
        cls.dotnet = os.environ.get("LAPRF_DOTNET") or shutil.which("dotnet")
        locations = [os.environ.get("LAPRF_CSHARP_REFERENCE"),
                     os.environ.get("LAPRF_TRACKSIDE_REFERENCE")]
        if not cls.dotnet or not all(locations):
            raise unittest.SkipTest("set both C# reference paths and LAPRF_DOTNET")
        cls.tmp = tempfile.TemporaryDirectory(prefix="laprf-public-clients-")
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.work = Path(cls.tmp.name)
        cls.env = dict(os.environ, DOTNET_CLI_TELEMETRY_OPTOUT="1", DOTNET_NOLOGO="1")
        cls.clients = {}
        for name, root, folder in zip(
                ("ImmersionRC", "FPVTrackside"), locations,
                ("Shared", "Timing/ImmersionRC")):
            source = Path(root).resolve() / folder
            project = cls.work / name
            project.mkdir()
            xml = ET.Element("Project", Sdk="Microsoft.NET.Sdk")
            props = ET.SubElement(xml, "PropertyGroup")
            for tag, value in (("OutputType", "Exe"), ("TargetFramework", "net8.0"),
                               ("EnableDefaultCompileItems", "false")):
                ET.SubElement(props, tag).text = value
            items = ET.SubElement(xml, "ItemGroup")
            for file in (source / "LapRFProtocol.cs", source / "CRCCalc.cs",
                         source / "PassingRecord.cs",
                         ROOT / "test/public_laprf_client/Program.cs",
                         ROOT / "test/public_laprf_client/LogStub.cs"):
                if not file.is_file():
                    raise RuntimeError(f"missing unchanged reference source: {file}")
                ET.SubElement(items, "Compile", Include=str(file))
            csproj = project / "Oracle.csproj"
            ET.ElementTree(xml).write(csproj, encoding="utf-8", xml_declaration=True)
            built = subprocess.run([cls.dotnet, "build", str(csproj), "-c", "Release",
                                    "--nologo", "-v:q"], env=cls.env,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            if built.returncode:
                raise RuntimeError(f"{name} client build failed:\n{built.stdout}")
            dll = project / "bin/Release/net8.0/Oracle.dll"
            fixtures = json.loads(subprocess.check_output(
                [cls.dotnet, str(dll)], env=cls.env, text=True))
            cls.clients[name] = (dll, fixtures)
        cls.endpoint_executable = cls.work / "endpoint"
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++14", "-O2",
                        "-Wall", "-Wextra", "-I", str(ROOT / "src"),
                        str(ROOT / "src/laprf_usb.cpp"),
                        str(ROOT / "test/laprf_client_harness.cpp"),
                        "-o", str(cls.endpoint_executable)], check=True)

    def endpoint(self, live):
        # FirmwareHarness has no options; start the same line protocol with
        # the explicit profile argument while preserving its reader helpers.
        instance = FirmwareHarness.__new__(FirmwareHarness)
        instance.process = subprocess.Popen(
            [str(type(self).endpoint_executable)] + (["--livetime"] if live else []),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.addCleanup(instance.close)
        return instance

    def test_public_encoders_match_independent_python_client(self):
        lp = self.lp
        expected = {
            "read_rf": lp.encode_get_rf_setup_record(),
            "set_f4": (lp.Encoder(lp.RecordType.RF_SETUP).encode_u8_field(1, 1)
                       .encode_u16_field(0x20, 1).encode_u16_field(0x25, 5800).finish()),
            "status_100ms": lp.encode_set_status_interval_record(100),
            "rssi_200ms": (lp.Encoder(lp.RecordType.RSSI).encode_u8_field(0x24, 1)
                           .encode_u32_field(0x25, 200).finish()),
            "clock": lp.encode_get_rtc_time_record(),
            "min_lap_1000ms": lp.encode_set_min_lap_time_record(1000),
            "save": lp.encode_save_record(),
            **{f"state_{n}": lp.encode_set_state_record(n) for n in range(3)},
        }
        for client, (_, fixtures) in self.clients.items():
            for name, packet in expected.items():
                with self.subTest(client=client, request=name):
                    self.assertEqual(bytes.fromhex(fixtures[name]), packet)

    def test_real_csharp_status_decoders_read_every_seat(self):
        for client, (dll, _) in self.clients.items():
            for live in (False, True):
                with self.subTest(client=client, live=live):
                    device = self.endpoint(live)
                    # Configure all seats through the real Python encoder.
                    for slot in range(8):
                        device.feed(1000 + slot, self.lp.encode_set_rf_setup_record(
                            slot + 1, True, 2, slot + 1, 5658 + 37 * slot, 59, 3200))
                        device.command(f"sample {slot} {100 + slot * 10} 110000")
                    events = device.feed(120000, self.lp.Encoder(self.lp.RecordType.STATUS).finish())
                    wire = FirmwareHarness.tx_bytes(events)
                    actual = json.loads(subprocess.check_output(
                        [self.dotnet, str(dll), "status", wire.hex()],
                        env=self.env, text=True))
                    self.assertEqual(actual, [400 + slot * 40 for slot in range(8)])

    def test_public_queries_survive_split_and_coalesced_streams(self):
        for client, (_, fixtures) in self.clients.items():
            for live in (False, True):
                with self.subTest(client=client, live=live):
                    device = self.endpoint(live)
                    stream = bytes.fromhex(fixtures["read_rf"] + fixtures["clock"])
                    events = []
                    for i, byte in enumerate(stream):
                        events.extend(device.feed(1000 + i, bytes([byte])))
                    replies = self.lp.decode(FirmwareHarness.tx_bytes(events))
                    self.assertEqual(sum(isinstance(r, self.lp.RFSetupEvent) for r in replies), 8)
                    self.assertEqual(sum(isinstance(r, self.lp.TimeEvent) for r in replies), 1)
                    events = device.feed(123456789, stream)
                    replies = self.lp.decode(FirmwareHarness.tx_bytes(events))
                    clock = next(r for r in replies if isinstance(r, self.lp.TimeEvent))
                    self.assertEqual(clock.time_rtc_time, 123456789)
                    self.assertEqual(clock.rtc_time, 123456 if live else 123456789)

    def test_passages_with_mac_ids_decode_in_both_original_clients(self):
        # These raw MAC suffixes made the old C# parsers misread decoder-ID
        # bytes as pilot/time tags; use the same derivation as production.
        raw_ids = (0x00050001, 0x00000802, 0x0001AB00, 0xBE0E24D8)
        for client, (dll, _) in self.clients.items():
            for live in (False, True):
                for raw_id in raw_ids:
                    with self.subTest(client=client, live=live, raw_id=hex(raw_id)):
                        device = self.endpoint(live)
                        mac = bytes([0x38, 0x44]) + raw_id.to_bytes(4, "big")
                        device.command("decoder_mac " + mac.hex(" "))
                        device.command("sample 0 100 110000")
                        device.command("sample 0 900 120000")
                        events = device.command("sample 0 100 130000")
                        wire = FirmwareHarness.tx_bytes(events)
                        actual = json.loads(subprocess.check_output(
                            [self.dotnet, str(dll), "passing", wire.hex()],
                            env=self.env, text=True))
                        self.assertEqual(actual, [{"pilot": 1, "time": 120000, "number": 1}])


if __name__ == "__main__":
    unittest.main()
