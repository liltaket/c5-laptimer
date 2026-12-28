#!/usr/bin/env python3
"""Signed update packages for the timer, sent over the gate link by a base
station (src/ota_manifest.h, src/ota_proto.h).

    ota_package.py keygen                  # a new signing key; writes src/ota_key.cpp
    ota_package.py make firmware.bin -o update.c5u [--from old.bin ...]
    ota_package.py show update.c5u

A package holds the new image whole (zlib) and as deltas from older images
(a detools patch, then zlib); the base station sends the delta for the image
the timer runs if there is one, else the whole image. Every part carries a
manifest signed with the key; the timer takes nothing else.

The build makes one by itself (tools/ota_build.py): it keeps the last
images it built and puts deltas from them in
.pio/build/<env>/update.c5u.

Package: "C5UP", version (1), count (1), 2 reserved bytes, then count x
(manifest, payload). Needs: cryptography (in PlatformIO's Python),
detools for deltas, and zopfli to publish.
"""
import argparse
import functools
import hashlib
import os
import re
import struct
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
KEY_FILE = Path(os.environ.get("C5LT_OTA_KEY", Path.home() / ".config" / "c5-laptimer" / "ota-signing-key"))
KEY_CPP = HERE.parent / "src" / "ota_key.cpp"
# The images the build made last (tools/ota_build.py), by ELF id.
IMAGE_CACHE = HERE.parent / ".pio" / "ota-images"

MANIFEST_MAGIC = b"C5U1"
PACKAGE_MAGIC = b"C5UP"
PACKAGE_VERSION = 1
KIND_FULL, KIND_DELTA = 1, 2
SIGNED_BYTES = 132
MANIFEST_BYTES = SIGNED_BYTES + 64
APP_DESC_MAGIC = 0xABCD5432
STATION_CHIP = 9   # ESP32-S3, as its image header says (esp_image_header_t.chip_id)
SLOT_BYTES = 0x1E0000   # partitions.csv: ota_0, ota_1
# The largest package the base station keeps: its share of the spiffs partition
# (below voiceFlash::kRegionStart) less the header's sector.
VOICE_FLASH_H = HERE.parent.parent / "basestation" / "common" / "voice_flash.h"
PACKAGE_ROOM = int(re.search(r"kRegionStart\s*=\s*(0x[0-9A-Fa-f]+)", VOICE_FLASH_H.read_text())[1], 16) - 4096
# What a base station on 0.1.0-alpha.9 keeps. Its page sends whatever
# latest.json's "package" names, so that one stays within it.
ALPHA9_ROOM = 0x0E0000 - 4096
# The most latest.json's "delta_package" has. Since 0.1.0-alpha.18 a page sends
# the base station only the part its timer needs; an older one takes "package"
# when this is more than the base station keeps.
DELTAS_ROOM = 0x180000
# The most parts (the whole image and its deltas) the base station takes in
# one package (Updater::kMaxParts, basestation/common/ota_update.h).
MAX_PARTS = 8
# What stands in web/js/spotify.js (SPOT_APP) until the page has its own Client ID at Spotify.
MADE_UP_APP = b"0" * 32


class Error(Exception):
    pass


def image_hash(data):
    """kHash: the first 32 bytes of SHA-512."""
    return hashlib.sha512(data).digest()[:32]


def app_info(image):
    """(ELF id, version text) from an ESP-IDF app image: its esp_app_desc_t
    leads the first segment (24-byte image header, 8-byte segment header)."""
    if len(image) < 256 or image[0] != 0xE9:
        raise Error("not an ESP32 app image (firmware.bin)")
    magic = struct.unpack_from("<I", image, 32)[0]
    if magic != APP_DESC_MAGIC:
        raise Error("no app description in the image")
    version = image[48:80].split(b"\0", 1)[0]
    return image[176:184], version


def has_made_up_app(image):
    """Whether a page in the image, each a gzip stream, has the made-up Client ID."""
    at = image.find(b"\x1f\x8b\x08")
    while at >= 0:
        try:
            if MADE_UP_APP in zlib.decompressobj(31).decompress(image[at:]):
                return True
        except zlib.error:   # these three bytes were something else
            pass
        at = image.find(b"\x1f\x8b\x08", at + 1)
    return False


def with_version(image, version):
    """The image with another version text in its esp_app_desc_t (32 bytes
    at offset 48), its checksum byte and appended SHA-256 made anew, as
    esptool would have written them. For builds whose framework fixes the
    version (the base station's Arduino)."""
    app_info(image)
    text = version.encode()
    if len(text) >= 32:
        raise Error(f"version {version!r} longer than 31 bytes")
    img = bytearray(image)
    old, new = bytes(img[48:80]), text.ljust(32, b"\0")
    img[48:80] = new
    at = 24
    for _ in range(img[1]):   # the segments: an 8-byte header, then the data
        at += 8 + struct.unpack_from("<I", img, at + 4)[0]
    at += 15 - at % 16   # the checksum: XOR of all segment data (0xEF seed), in the last byte of a 16-byte block
    for a, b in zip(old, new):
        img[at] ^= a ^ b
    at += 1
    if img[23]:   # hash_appended
        img[at:at + 32] = hashlib.sha256(img[:at]).digest()
    return bytes(img)


def load_private_key(path=KEY_FILE):
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

    try:
        seed = bytes.fromhex(Path(path).read_text().strip())
    except FileNotFoundError:
        raise Error(f"no signing key at {path}: run 'ota_package.py keygen' (or set C5LT_OTA_KEY)")
    if len(seed) != 32:
        raise Error(f"{path}: not a 32-byte key in hex")
    return Ed25519PrivateKey.from_private_bytes(seed)


def public_bytes(key):
    from cryptography.hazmat.primitives import serialization

    return key.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)


def manifest(key, kind, image, payload, base=None):
    """The signed manifest (src/ota_manifest.h)."""
    elf_id, version = app_info(image)
    if base is not None:
        from_id = app_info(base)[0]
        from_size, from_hash = len(base), image_hash(base)
    else:
        from_id, from_size, from_hash = bytes(8), 0, bytes(32)
    body = (MANIFEST_MAGIC + bytes([kind, 0, 0, 0]) + struct.pack("<II", len(image), len(payload)) +
            image_hash(image) + struct.pack("<I", from_size) + from_hash + from_id + elf_id +
            version[:32].ljust(32, b"\0"))
    assert len(body) == SIGNED_BYTES
    return body + key.sign(body)


def quick(data):
    return zlib.compress(data, 9)


@functools.lru_cache(maxsize=2 * MAX_PARTS)   # the same part goes into several tries
def smallest(data):
    """A zlib stream like quick()'s, some percent smaller for seconds of work:
    for what is published, where it can decide whether a delta fits."""
    import zopfli.zlib

    return zopfli.zlib.compress(data, numiterations=5)


def narrow(data):
    """A zlib stream with a 4 KB window, 3 % larger than smallest()'s: the base
    station unpacks its own image while it does all its other work, and 32 KB
    in one piece is more than it has left after some hours."""
    z = zlib.compressobj(9, zlib.DEFLATED, 12, 9)
    return z.compress(data) + z.flush()


def patch_from(base, image):
    import io

    import detools

    patch = io.BytesIO()
    detools.create_patch(io.BytesIO(base), io.BytesIO(image), patch, compression="none")
    return patch.getvalue()


def package(key, image, bases=(), pack=quick):
    """The package: the whole image, then a delta from each base image."""
    if len(image) > SLOT_BYTES:
        raise Error("image larger than the app slot")
    if image[12] | image[13] << 8 == STATION_CHIP:
        pack = narrow
    parts = []
    payload = pack(image)
    parts.append(manifest(key, KIND_FULL, image, payload) + payload)
    seen = {app_info(image)[0]}
    for base in bases:
        base_id = app_info(base)[0]
        if base_id in seen:
            continue
        seen.add(base_id)
        payload = pack(patch_from(base, image))
        parts.append(manifest(key, KIND_DELTA, image, payload, base) + payload)
    if len(parts) > MAX_PARTS:
        raise Error(f"{len(parts)} parts, more than the base station takes ({MAX_PARTS})")
    return PACKAGE_MAGIC + bytes([PACKAGE_VERSION, len(parts), 0, 0]) + b"".join(parts)


def package_fitting(key, image, bases=(), room=PACKAGE_ROOM, pack=quick):
    """package() with the deltas from as many of the bases (newest first) as
    fit the base station, in parts and in bytes; Error if even the whole
    image alone does not."""
    seen = {app_info(image)[0]}
    unique = []
    for base in bases:
        base_id = app_info(base)[0]
        if base_id not in seen:
            seen.add(base_id)
            unique.append(base)
    bases = unique[:MAX_PARTS - 1]
    while True:
        data = package(key, image, bases, pack)
        if len(data) <= room or not bases:
            break
        bases.pop()   # the oldest delta out
    if len(data) > room:
        raise Error(f"{len(data)} bytes, more than the base station keeps ({room})")
    return data


def packages_to_publish(key, image, bases=(), pack=quick):
    """(package, larger): latest.json's "package", which every base station in
    use takes, and one with more deltas for pages that send only a part of
    it, or None when one package serves both."""
    larger = package_fitting(key, image, bases, DELTAS_ROOM, pack)
    if len(larger) <= ALPHA9_ROOM:
        return larger, None
    data = package(key, image, pack=pack)
    if len(data) > ALPHA9_ROOM:
        data = package_fitting(key, image, bases, pack=pack)
    return data, larger if len(larger) > len(data) else None


def signed_by(data, pub):
    """Whether every part's manifest is signed with the public key pub."""
    from cryptography.exceptions import InvalidSignature
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey

    key = Ed25519PublicKey.from_public_bytes(pub)
    at = 8
    for part in parse(data):
        m = data[at:at + MANIFEST_BYTES]
        try:
            key.verify(m[SIGNED_BYTES:], m[:SIGNED_BYTES])
        except InvalidSignature:
            return False
        at += MANIFEST_BYTES + part[2]
    return True


def whole_image(data):
    """The new image a package carries, from its whole part, its hash checked."""
    parts = parse(data)
    kind, image_size, payload_size = parts[0][:3]
    if kind != KIND_FULL:
        raise Error("the package does not start with the whole image")
    m = data[8:8 + MANIFEST_BYTES]
    image = zlib.decompress(data[8 + MANIFEST_BYTES:8 + MANIFEST_BYTES + payload_size])
    if len(image) != image_size or image_hash(image) != m[16:48]:
        raise Error("the whole image does not match its manifest")
    return image


def parse(data):
    """The parts of a package: (kind, image size, payload size, ELF id, from ELF id, version)."""
    if data[:4] != PACKAGE_MAGIC or data[4] != PACKAGE_VERSION:
        raise Error("not an update package")
    at, parts = 8, []
    for _ in range(data[5]):
        m = data[at:at + MANIFEST_BYTES]
        if len(m) != MANIFEST_BYTES or m[:4] != MANIFEST_MAGIC:
            raise Error("damaged package")
        image_size, payload_size = struct.unpack_from("<II", m, 8)
        parts.append((m[4], image_size, payload_size, m[92:100], m[84:92], m[100:132].split(b"\0", 1)[0]))
        at += MANIFEST_BYTES + payload_size
    if at != len(data):
        raise Error("damaged package")
    return parts


def keygen(path, force):
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

    path = Path(path)
    if path.exists() and not force:
        raise Error(f"{path} exists: keep it, or --force to replace it (images signed with it stop updating)")
    key = Ed25519PrivateKey.generate()
    seed = key.private_bytes(serialization.Encoding.Raw, serialization.PrivateFormat.Raw,
                             serialization.NoEncryption())
    path.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        f.write(seed.hex() + "\n")
    write_key_cpp(public_bytes(key))
    print(f"signing key: {path} (keep it private, and keep a copy)")
    print(f"public key:  {KEY_CPP}")


def write_key_cpp(pub):
    rows = ", ".join(f"0x{b:02x}" for b in pub)
    KEY_CPP.write_text(
        "// The key firmware updates over the gate link must be signed with\n"
        "// (ota_manifest.h). Written by tools/ota_package.py keygen; the private\n"
        "// half stays on the build computer.\n"
        '#include "ota_manifest.h"\n\n'
        "namespace ota {\n\n"
        f"const uint8_t kPublicKey[kPublicKeyBytes] = {{{rows}}};\n\n"
        "}  // namespace ota\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    k = sub.add_parser("keygen", help="make a new signing key")
    k.add_argument("--key", default=KEY_FILE)
    k.add_argument("--force", action="store_true")
    m = sub.add_parser("make", help="make a package")
    m.add_argument("image")
    m.add_argument("-o", "--out", required=True)
    m.add_argument("--from", dest="bases", nargs="*", default=[], help="older images to make deltas from")
    m.add_argument("--key", default=KEY_FILE)
    s = sub.add_parser("show", help="list a package's parts")
    s.add_argument("package")
    a = ap.parse_args()
    try:
        if a.cmd == "keygen":
            keygen(a.key, a.force)
        elif a.cmd == "make":
            data = package(load_private_key(a.key), Path(a.image).read_bytes(),
                           [Path(b).read_bytes() for b in a.bases])
            Path(a.out).write_bytes(data)
            show(data)
        else:
            show(Path(a.package).read_bytes())
    except Error as e:
        sys.exit(f"ota_package: {e}")


def show(data):
    for kind, image_size, payload_size, elf_id, from_id, version in parse(data):
        what = "full" if kind == KIND_FULL else f"delta from {from_id.hex()}"
        print(f"{version.decode(errors='replace')} {elf_id.hex()}: {what}, {payload_size} bytes "
              f"({image_size} unpacked)")
    if has_made_up_app(whole_image(data)):
        print("For tests only: its page has a made-up Client ID at Spotify")


if __name__ == "__main__":
    main()
