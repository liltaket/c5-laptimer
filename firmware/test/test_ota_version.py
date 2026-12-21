"""ota_package.with_version: the base station's build gets the release's
version (basestation/station/tools/station_build.py). A small ESP app image
is built here the way esptool lays one out, once with each version, and the
patched one must match the one built with the new version byte for byte:
the app description, the checksum byte and the appended SHA-256."""
import hashlib
import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import ota_package  # noqa: E402


def image(version, hash_appended=True):
    desc = struct.pack("<II8x", ota_package.APP_DESC_MAGIC, 0) + version.encode().ljust(32, b"\0")
    desc += b"project".ljust(32, b"\0") + bytes(64) + bytes(range(32)) + bytes(48)   # time, date, idf, ELF sha
    segments = [desc + bytes(100), bytes(range(256)) * 3]
    head = bytearray(24)
    head[0], head[1], head[12], head[23] = 0xE9, len(segments), 9, 1 if hash_appended else 0
    out = bytearray(head)
    check = 0xEF
    for k, data in enumerate(segments):
        out += struct.pack("<II", 0x3C000000 + k * 0x10000, len(data)) + data
        for b in data:
            check ^= b
    out += bytes(15 - len(out) % 16) + bytes([check])
    if hash_appended:
        out += hashlib.sha256(out).digest()
    return bytes(out)


class WithVersion(unittest.TestCase):
    def test_as_if_built_with_it(self):
        for appended in (True, False):
            old, new = image("4c00f0f", appended), image("0.1.0-alpha.5+gate", appended)
            self.assertEqual(ota_package.with_version(old, "0.1.0-alpha.5+gate"), new)
            self.assertEqual(ota_package.app_info(new)[1], b"0.1.0-alpha.5+gate")

    def test_the_same_version_changes_nothing(self):
        self.assertEqual(ota_package.with_version(image("1.2.3"), "1.2.3"), image("1.2.3"))

    def test_too_long(self):
        with self.assertRaises(ota_package.Error):
            ota_package.with_version(image("1"), "x" * 32)


if __name__ == "__main__":
    unittest.main()
