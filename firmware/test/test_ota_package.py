"""ota_package.packages_to_publish: what ota_publish.py puts in latest.json.
"package" must fit a base station on alpha.9, whose page sends it unasked;
deltas that would not go into "delta_package". The signature and the patch
maker are stood in for (the PC tests have neither cryptography nor detools)."""
import os
import struct
import sys
import unittest
import zlib
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import ota_package  # noqa: E402


class Key:
    def sign(self, body):
        return bytes(64)


def image(build, size):
    """An app image that does not compress, told apart by its ELF id."""
    head = bytearray(256)
    head[0] = 0xE9
    struct.pack_into("<I", head, 32, ota_package.APP_DESC_MAGIC)
    head[176:184] = bytes([build]) * 8
    return bytes(head) + os.urandom(size - len(head))


def publish(size, delta):
    with mock.patch.object(ota_package, "patch_from", lambda base, new: os.urandom(delta)):
        return ota_package.packages_to_publish(Key(), image(2, size), [image(1, 1000)])


def kinds(data):
    return [p[0] for p in ota_package.parse(data)]


FULL, DELTA = ota_package.KIND_FULL, ota_package.KIND_DELTA


class Publish(unittest.TestCase):
    def test_one_package_while_it_fits_alpha9(self):
        data, larger = publish(825_000, 50_000)
        self.assertEqual(kinds(data), [FULL, DELTA])
        self.assertIsNone(larger)

    def test_a_delta_alpha9_has_no_room_for_goes_beside(self):
        data, larger = publish(825_000, 120_000)
        self.assertEqual(kinds(data), [FULL])
        self.assertLessEqual(len(data), ota_package.ALPHA9_ROOM)
        self.assertEqual(kinds(larger), [FULL, DELTA])

    def test_an_image_too_large_for_alpha9(self):
        data, larger = publish(950_000, 50_000)
        self.assertEqual(kinds(data), [FULL, DELTA])
        self.assertIsNone(larger)

    def test_a_delta_no_station_has_room_for_beside_the_image_goes_too(self):
        data, larger = publish(825_000, 300_000)
        self.assertEqual(kinds(data), [FULL])
        self.assertEqual(kinds(larger), [FULL, DELTA])
        self.assertGreater(len(larger), ota_package.PACKAGE_ROOM)   # the page sends one part

    def test_a_delta_near_the_whole_image_is_left_out(self):
        data, larger = publish(825_000, 800_000)
        self.assertEqual(kinds(data), [FULL])
        self.assertIsNone(larger)


class Window(unittest.TestCase):
    """The first byte of a zlib stream says how large a window unpacks it."""

    def window(self, chip):
        data = bytearray(image(2, 50_000))
        struct.pack_into("<H", data, 12, chip)
        packed = ota_package.package(Key(), bytes(data), pack=ota_package.quick)
        self.assertEqual(zlib.decompress(packed[8 + ota_package.MANIFEST_BYTES:]), data)
        return 256 << (packed[8 + ota_package.MANIFEST_BYTES] >> 4)

    def test_the_base_stations_is_small(self):
        self.assertEqual(self.window(ota_package.STATION_CHIP), 4096)

    def test_the_timers_is_not(self):
        self.assertEqual(self.window(23), 32768)


if __name__ == "__main__":
    unittest.main()
