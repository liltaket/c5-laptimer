"""PlatformIO post-build script for the base station's firmware.bin:

- it is checked (image_check.py), and the build fails if it is not right;
- its version, which the Arduino framework fixes, becomes the release's:
  PROJECT_VER of the timer firmware (firmware/CMakeLists.txt), with "+gate"
  for its build tag (ota_package.with_version);
- then its signed update package, .pio/build/<env>/station.c5u: the whole
  image (ota_package.py), which the page uploads to POST
  /api/station/firmware (src/self_flash.h).

No signing key or no cryptography: no package, and it says so; the
firmware build itself still succeeds.
"""
import os
import re
import sys

Import("env")  # noqa: F821 (SCons)

project_dir = env.subst("$PROJECT_DIR")  # noqa: F821
firmware = os.path.join(project_dir, "..", "..", "firmware")
sys.path.insert(0, os.path.join(firmware, "tools"))
sys.path.insert(0, os.path.join(project_dir, "tools"))
import image_check  # noqa: E402
import ota_package  # noqa: E402


def release_version():
    text = open(os.path.join(firmware, "CMakeLists.txt")).read()
    m = re.search(r'set\(PROJECT_VER "([^"+]+)', text)
    if not m:
        raise ota_package.Error("no PROJECT_VER in firmware/CMakeLists.txt")
    return m.group(1) + "+gate"


def finish(source, target, env):
    build_dir = env.subst("$BUILD_DIR")
    image_path = os.path.join(build_dir, env.subst("${PROGNAME}.bin"))
    out = os.path.join(build_dir, "station.c5u")
    if os.path.exists(out):
        os.remove(out)   # never a package of an older build next to this one
    image_check.check(env, os.path.getsize(image_path))
    version = release_version()
    image = ota_package.with_version(open(image_path, "rb").read(), version)
    with open(image_path, "wb") as f:
        f.write(image)
    try:
        key = ota_package.load_private_key()
    except ImportError:
        print("station package: not made: cryptography missing from PlatformIO's Python")
        return
    except (OSError, ota_package.Error) as e:
        print(f"station package: not made: no signing key ({e}); see firmware/tools/ota_package.py keygen")
        return
    data = ota_package.package(key, image)
    with open(out, "wb") as f:
        f.write(data)
    print(f"station package: {os.path.relpath(out, project_dir)} for {version}, {len(data) // 1024} KB")


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", finish)  # noqa: F821
