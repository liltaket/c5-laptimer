"""PlatformIO post-build script: the signed update package for the base
station (tools/ota_package.py), .pio/build/<env>/update.c5u, after each
firmware.bin.

It keeps the last KEEP images built in .pio/ota-images (by ELF id, so a
rebuild of the same code is one image) and puts a delta from each of them
in the package, newest first, as many as fit the base station's package
partition (basestation/station/src/ota_store.h) and its part count. A timer that runs one of
them gets only the changes; any other gets the whole image.

No signing key (ota_package.py keygen) or no cryptography: no package, and
it says so; the firmware build itself still succeeds. No detools: only the
whole image.
"""
import os
import sys
import time

Import("env")  # noqa: F821 (SCons)

project_dir = env.subst("$PROJECT_DIR")  # noqa: F821
sys.path.insert(0, os.path.join(project_dir, "tools"))
import ota_package  # noqa: E402

KEEP = ota_package.MAX_PARTS - 1   # one delta per kept image, after the whole one


def say(text):
    print(f"update package: {text}")


def make_package(source, target, env):
    build_dir = env.subst("$BUILD_DIR")
    image_path = os.path.join(build_dir, env.subst("${PROGNAME}.bin"))
    out = os.path.join(build_dir, "update.c5u")
    if os.path.exists(out):
        os.remove(out)   # never a package of an older build next to this one
    try:
        key = ota_package.load_private_key()
    except ImportError:
        say("not made: cryptography missing from PlatformIO's Python")
        return
    except (OSError, ota_package.Error) as e:
        say(f"not made: no signing key ({e}); see tools/ota_package.py keygen")
        return
    image = open(image_path, "rb").read()
    try:
        elf_id, version = ota_package.app_info(image)
    except ota_package.Error as e:
        say(f"not made: {e}")
        return

    cache = ota_package.IMAGE_CACHE
    os.makedirs(cache, exist_ok=True)
    mine = os.path.join(cache, elf_id.hex() + ".bin")
    with open(mine, "wb") as f:
        f.write(image)
    images = sorted((os.path.join(cache, n) for n in os.listdir(cache) if n.endswith(".bin")),
                    key=os.path.getmtime, reverse=True)
    for old in images[KEEP + 1:]:
        os.remove(old)
    bases = [open(p, "rb").read() for p in images[1:KEEP + 1] if p != mine]

    try:
        import detools  # noqa: F401
    except ImportError:
        if bases:
            say("detools missing (requirements-build.txt): the whole image only")
        bases = []
    start = time.time()
    try:
        data = ota_package.package_fitting(key, image, bases)
    except ota_package.Error as e:
        say(f"not made: {e}")
        return
    with open(out, "wb") as f:
        f.write(data)
    parts = ota_package.parse(data)
    deltas = ", ".join(f"{p[2] // 1024} KB" for p in parts[1:])
    say(f"{os.path.relpath(out, project_dir)} for {version.decode(errors='replace')}: whole {parts[0][2] // 1024} KB"
        + (f", deltas {deltas}" if deltas else ", no deltas yet") + f" ({time.time() - start:.1f} s)")


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", make_package)  # noqa: F821
