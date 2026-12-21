"""ota_publish: what it publishes is built from the checkout by itself, so an
image left on the disk by an older commit never goes out under a new name."""
import argparse
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import ota_package  # noqa: E402
import ota_publish  # noqa: E402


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

    def test_a_named_image_needs_allow_dirty(self):
        for args in ({"image": "x.bin", "station": None}, {"image": None, "station": "x.bin"}):
            with self.assertRaises(SystemExit) as e:
                ota_publish.publish(argparse.Namespace(allow_dirty=False, **args))
            self.assertIn("which commit", str(e.exception))


if __name__ == "__main__":
    unittest.main()
