"""Builds page_host.cpp: page_host.py prints where the program is. $CXX or g++; again when a source changed."""
import concurrent.futures
import hashlib
import os
import re
import subprocess
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
BASE = os.path.dirname(HERE)


def main_part():
    """The page's part of station/src/main.cpp: what answers a request, and what that uses."""
    with open(os.path.join(BASE, "station/src/main.cpp"), encoding="utf-8") as f:
        text = f.read()

    def cut(first, last):
        at = text.index("\n" + first) + 1   # ValueError: it has another name now
        return text[at:text.index("\n" + last, at) + 1]
    return "\n".join((cut("String form() {", "}\n") + "}\n", cut("int gogglesApi(", "}\n") + "}\n", cut("int stationApi(", "void servePage() {")))


def sources():
    """As run.sh builds test_pairs, and what the page needs beside the link."""
    with open(os.path.join(HERE, "run.sh"), encoding="utf-8") as f:
        text = f.read()
    lists = dict(re.findall(r"^(\w+)=\((.*?)\)$", text, re.S | re.M))
    words = lists["course"]
    for _ in range(3):
        words = re.sub(r'"\$\{(\w+)\[@\]\}"', lambda m: lists[m[1]], words)
    found = [w for w in words.split() if w.endswith((".cpp", ".c")) and w != "test/test_pairs.cpp"]
    return ["test/page_host.cpp", *dict.fromkeys(found), *(f"common/{x}.cpp" for x in ("dongle_number", "kept", "sim_mode", "sim_pad", "sim_frame", "sim_talk", "elrs_air", "modem_frame"))]


def host():
    part, files, h = main_part(), sources(), hashlib.sha256()
    h.update(part.encode())
    for folder in ("test", "common", "../firmware/src", "../firmware/test"):
        for name in sorted(os.listdir(os.path.join(BASE, folder))):
            if name.endswith((".h", ".cpp")):
                with open(os.path.join(BASE, folder, name), "rb") as f:
                    h.update(name.encode() + b"\0" + f.read())
    folder = os.path.join(BASE, ".pio/test")
    out = os.path.join(folder, f"page_host-{h.hexdigest()[:16]}")
    if os.path.exists(out):
        return out
    os.makedirs(folder, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        with open(os.path.join(tmp, "main_part.inc"), "w", encoding="utf-8") as f:
            f.write(part)

        def one(k):
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O1", "-Wall", "-Wextra", "-Werror", "-I", tmp, "-I", "common", "-I", "../firmware/src",
                            "-I", "../firmware/test/third_party/miniz", "-c", files[k], "-o", f"{tmp}/{k}.o"], cwd=BASE, check=True)
        with concurrent.futures.ThreadPoolExecutor(min(4, os.cpu_count() or 1)) as pool:
            list(pool.map(one, range(len(files))))
        subprocess.run([os.environ.get("CXX", "g++"), *(f"{tmp}/{k}.o" for k in range(len(files))), "-o", f"{tmp}/out"], check=True)
        os.replace(f"{tmp}/out", out)
    return out


if __name__ == "__main__":
    print(host())
