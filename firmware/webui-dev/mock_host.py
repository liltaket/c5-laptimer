"""Builds the programs that answer for the firmware in the mock server (modes_host.cpp, laps_host.cpp), with $CXX or g++."""
import concurrent.futures
import hashlib
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.join(HERE, "..", "..")
FOLDERS = ("firmware/webui-dev", "firmware/src", "firmware/test", "basestation/common")


def build(sources):
    """The program of those sources, the first with its main(): built if it is not there yet, and again when one of them or a header changed."""
    h = hashlib.sha256()
    for folder in FOLDERS:
        for name in sorted(os.listdir(os.path.join(REPO, folder))):
            if name.endswith(".h") or f"{folder}/{name}" in sources:
                with open(os.path.join(REPO, folder, name), "rb") as f:
                    h.update(name.encode() + b"\0" + f.read())
    folder = os.path.join(REPO, "firmware/.pio/test")
    out = os.path.join(folder, f"{os.path.splitext(os.path.basename(sources[0]))[0]}-{h.hexdigest()[:16]}")
    if os.path.exists(out):
        return out
    os.makedirs(folder, exist_ok=True)
    cxx = os.environ.get("CXX", "g++")
    with tempfile.TemporaryDirectory(dir=folder) as part:   # several mock servers may start at once
        def one(k):
            subprocess.run([cxx, "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-I", os.path.join(REPO, "firmware/src"), "-I", os.path.join(REPO, "basestation/common"),
                            "-c", os.path.join(REPO, sources[k]), "-o", f"{part}/{k}.o"], check=True)
        with concurrent.futures.ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as pool:
            list(pool.map(one, range(len(sources))))
        subprocess.run([cxx, *(f"{part}/{k}.o" for k in range(len(sources))), "-o", f"{part}/out"], check=True)
        os.replace(f"{part}/out", out)
    return out



def all_of_them():
    """Built one after the other, before several mock servers want them."""
    import mock_laps
    import mock_modes
    mock_laps.host()
    mock_modes.host()


if __name__ == "__main__":
    sys.path.insert(0, HERE)   # run with -I too
    all_of_them()
