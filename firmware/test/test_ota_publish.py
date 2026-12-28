"""ota_publish: what it publishes is built from the checkout by itself, so an
image left on the disk by an older commit never goes out under a new name.
And which published version its changes are made from when not all fit."""
import argparse
import gzip
import os
import re
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import ota_package  # noqa: E402
import ota_publish  # noqa: E402
import page_join  # noqa: E402


def image(version, chip=23):
    b = bytearray(4096)
    b[0], b[12] = 0xE9, chip
    struct.pack_into("<I", b, 32, ota_package.APP_DESC_MAGIC)
    b[48:80] = version.encode().ljust(32, b"\0")
    b[176:184] = bytes(range(8))
    return bytes(b)


class Built(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.project = Path(tmp.name)
        self.bin = self.project / ".pio" / "build" / "env" / "firmware.bin"
        self.bin.parent.mkdir(parents=True)
        self.release = ota_publish.release()

    def build(self, makes, code=0):
        """built() with a compiler that writes makes (None: nothing)."""
        def run(cmd, cwd, **_):
            self.assertEqual((Path(cwd), cmd[1:]), (self.project, ["run", "-e", "env"]))
            self.assertFalse(self.bin.exists())
            if makes:
                self.bin.write_bytes(makes)
            return argparse.Namespace(returncode=code)
        with mock.patch.object(ota_publish.subprocess, "run", run), mock.patch("builtins.print"):
            return ota_publish.built((self.project, "env", "tag"))

    def test_built_anew(self):
        new = image(f"{self.release}+tag")
        self.bin.write_bytes(image(f"{self.release}+tag", chip=1))   # of an older commit, by the same version
        self.assertEqual(self.build(new), new)

    def test_failed_build_publishes_no_old_image(self):
        self.bin.write_bytes(image(f"{self.release}+tag"))
        with self.assertRaises(SystemExit):
            self.build(None, code=1)

    def test_another_version_is_refused(self):
        for version in ("0.0.1+tag", f"{self.release}+other", self.release):
            with self.assertRaises(SystemExit):
                self.build(image(version))

    def test_a_made_up_client_id_is_refused(self):
        """Ours goes out, and so does a page with none."""
        page = page_join.join()
        self.assertEqual(len(re.findall(r'SPOT_APP = "(?:[0-9a-f]{32})?"', page)), 1)
        for app, refused in (("0123456789abcdef" * 2, False), ("", False), (ota_package.MADE_UP_APP.decode(), True)):
            packed = gzip.compress(re.sub(r'SPOT_APP = "[0-9a-f]*"', f'SPOT_APP = "{app}"', page).encode())
            new = image(f"{self.release}+tag") + b"\x1f\x8b\x08 no page" + packed + bytes(100)
            if refused:
                with self.assertRaisesRegex(SystemExit, "made-up"):
                    self.build(new)
            else:
                self.assertEqual(self.build(new), new)

    def test_a_named_image_needs_allow_dirty(self):
        for args in ({"image": "x.bin", "station": None}, {"image": None, "station": "x.bin"}):
            with self.assertRaises(SystemExit) as e:
                ota_publish.publish(argparse.Namespace(allow_dirty=False, **args))
            self.assertIn("which commit", str(e.exception))


class Key:
    def sign(self, body):
        return bytes(64)


class DeltaFirst(unittest.TestCase):
    """Two versions are published, and there is room for the changes from one."""
    OLD, NEWER = "01" * 8, "02" * 8

    def firmware(self, build, version, size=2000):
        b = bytearray(image(version)[:256]) + os.urandom(size - 256)
        b[176:184] = bytes([build]) * 8
        return bytes(b)

    def deltas(self, delta_first, delta_bytes=400_000):
        """The versions the changes in the dry run's largest package are from."""
        old = {"01" * 8: self.firmware(1, "a"), "02" * 8: self.firmware(2, "b")}
        latest = {"id": self.NEWER, "history": [{"id": self.NEWER, "version": "b"}, {"id": self.OLD, "version": "a"}]}
        packages = {f"{i}.c5u": ota_package.package(Key(), b) for i, b in old.items()}
        shown = []
        args = argparse.Namespace(allow_dirty=False, image=None, station=None, station_notes="", notes="", push=False,
                                  remote="origin", min_station_protocol=None, min_timer_protocol=None,
                                  delta_first=delta_first)
        with mock.patch.multiple(ota_publish, source_commit=lambda _: "c", local_images=lambda _: [],
                                 built=lambda *_: self.firmware(3, "c", 850_000),
                                 published=lambda _: ("head", latest, packages)), \
                mock.patch.multiple(ota_package, load_private_key=Key, show=shown.append,
                                    patch_from=lambda base, new: os.urandom(delta_bytes),
                                    smallest=ota_package.quick), \
                mock.patch.dict(sys.modules, {m: mock.Mock() for m in ("detools", "zopfli", "zopfli.zlib")}), \
                mock.patch("builtins.print"):
            ota_publish.publish(args)
        return [p[4].hex() for p in ota_package.parse(shown[0]) if p[0] == ota_package.KIND_DELTA]

    def test_the_newest_by_itself(self):
        self.assertEqual(self.deltas(None), [self.NEWER])

    def test_the_one_named(self):
        self.assertEqual(self.deltas(self.OLD), [self.OLD])

    def test_both_when_they_fit(self):
        self.assertEqual(self.deltas(self.OLD, 300_000), [self.OLD, self.NEWER])

    def test_nothing_published_without_the_one_named(self):
        for named, size in ((self.OLD, 800_000), ("03" * 8, 1000)):
            with self.assertRaises(SystemExit):
                self.deltas(named, size)


if __name__ == "__main__":
    unittest.main()
