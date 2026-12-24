#!/usr/bin/env python3
"""Makes the update fixtures the PC tests read (test/test_ota.cpp,
basestation/test/test_ota_link.cpp) with tools/ota_package.py itself and a
test key (never the real one): two small stand-in app images, a package of
the newer one (whole, and a delta from the older), and its parts; and the newer one as a base station's image.

    python3 make_fixtures.py     # needs cryptography and detools
"""
import random
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "tools"))
import ota_package  # noqa: E402
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey  # noqa: E402

TEST_SEED = bytes(range(32))   # test key only


def image(seed, elf_id, size, edits=()):
    """An app image as far as the tools look: header, app description with
    the ELF id, then code-like bytes (repeats and noise)."""
    rnd = random.Random(seed)
    head = bytearray(256)
    head[0] = 0xE9
    struct.pack_into("<I", head, 32, ota_package.APP_DESC_MAGIC)
    head[48:48 + 12] = b"test-1.0.0+c5"
    head[176:184] = elf_id
    body = bytearray()
    words = [rnd.randbytes(4) for _ in range(64)]
    while len(body) < size - len(head):
        body += rnd.choice(words) if rnd.random() < 0.8 else rnd.randbytes(4)
    data = head + body[:size - len(head)]
    for at, insert in edits:
        data[at:at] = insert
    return bytes(data)


def main():
    key = Ed25519PrivateKey.from_private_bytes(TEST_SEED)
    old = image(1, bytes.fromhex("0102030405060708"), 24000)
    new = bytearray(image(1, bytes.fromhex("1112131415161718"), 24000, [(5000, b"a new function" * 9),
                                                                          (17000, b"\x13\x37" * 40)]))
    new[9000:9016] = bytes(range(16))   # changed bytes
    new = bytes(new)
    pkg = ota_package.package(key, new, [old])
    (HERE / "test_key.pub").write_bytes(ota_package.public_bytes(key))
    (HERE / "old.bin").write_bytes(old)
    (HERE / "new.bin").write_bytes(new)
    (HERE / "update.c5u").write_bytes(pkg)
    at = 8
    for name in ("full", "delta"):
        m = pkg[at:at + ota_package.MANIFEST_BYTES]
        size = struct.unpack_from("<I", m, 12)[0]
        (HERE / f"{name}.manifest").write_bytes(m)
        (HERE / f"{name}.payload").write_bytes(pkg[at + len(m):at + len(m) + size])
        at += len(m) + size
    station = new[:12] + struct.pack("<H", ota_package.STATION_CHIP) + new[14:]
    (HERE / "station.c5u").write_bytes(ota_package.package(key, station))
    ota_package.show(pkg)


if __name__ == "__main__":
    main()
