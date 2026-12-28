#!/usr/bin/env python3
"""Publishes the firmware where the base station's update page looks for new
versions: the branch firmware-updates of this repository, read through
raw.githubusercontent.com (which, unlike release downloads, lets a page
fetch it).

    ota_publish.py --notes "A; B"         # shows what it would publish (notes: one item each)
    ota_publish.py --notes TEXT --push   # publishes it
    ota_publish.py --check               # reads it back as the page does
    ... --station                        # the base station's firmware too (its own update)

It builds what it publishes itself, from the checkout as it is: an image
found on the disk could be of an older commit. It signs a package of the
image on this machine (the key never leaves it), with deltas from the versions
published before and from the images this machine built last
(tools/ota_build.py), as many as DELTAS_ROOM takes. A timer on any of
them gets only the changes. When those make the package larger than an
alpha.9 base station keeps, "package" is the whole image alone and the one
with deltas is "delta_package". The page sends a station only the part of it
that its timer needs (since alpha.18; before that all of it, where it fits).

The branch holds one commit, replaced on each publish, so old packages do
not pile up in the repository. Each package is named by its image's ELF id
and the last KEEP stay, so a page that still has the previous latest.json
from a cache finds the package it names:

    latest.json
    packages/<ELF id>.c5u
    packages/<ELF id>.deltas.c5u   # only beside a delta_package

latest.json:

    {"version": "...", "id": "<ELF id, hex>", "commit": "<git commit>",
     "date": "<UTC>", "notes": "...", "package": "packages/<id>.c5u",
     "bytes": N, "parts": [{"kind": "full"|"delta", "from": "<ELF id>", "bytes": N}, ...],
     "delta_package": {"package", "bytes", "parts"},   # or absent
     "history": [{"version", "id", "commit", "date", "notes"}, ...]}   # newest first, this one too

It publishes only a clean checkout whose commit is on the remote, so the
commit it names is one anyone can look at. An image given by name is taken
with --allow-dirty only, and its commit is marked so.
"""
import argparse
import datetime
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import ota_package  # noqa: E402
import page_short  # noqa: E402

BRANCH = "firmware-updates"
KEEP = 4
HISTORY = 20
# The PlatformIO projects, their environments, and the build tag after the
# release in each image's version (the base station's: tools/station_build.py).
TIMER = (HERE.parent, "c5laptimer", "c5laptimer")
STATION = (HERE.parent.parent / "basestation" / "station", "s3", "gate")
# Where the base station's page reads it (web/js/update.js: PUBLISHED); the
# page runs on the base station, another origin.
RAW = "https://raw.githubusercontent.com/liltaket/c5-laptimer/" + BRANCH + "/"
ORIGIN = "http://192.168.7.1"


def gate_protocol():
    """The gate link protocol version from firmware/src/gate_link.h."""
    m = re.search(r"constexpr\s+uint8_t\s+kProtocol\s*=\s*(\d+)", (HERE.parent / "src" / "gate_link.h").read_text())
    if not m:
        sys.exit("firmware/src/gate_link.h has no kProtocol")
    return int(m.group(1))


def release():
    """PROJECT_VER without its build tag."""
    m = re.search(r'set\(PROJECT_VER "([^"+]+)', (HERE.parent / "CMakeLists.txt").read_text())
    if not m:
        sys.exit("firmware/CMakeLists.txt has no PROJECT_VER")
    return m.group(1)


def built(target, path=None):
    """The image of a target: built now, or the file named. It must carry the
    checkout's version."""
    project, env, tag = target
    if path is None:
        path = project / ".pio" / "build" / env / "firmware.bin"
        path.unlink(missing_ok=True)   # made anew, or missing: never an older one
        pio = shutil.which("pio") or str(Path.home() / ".platformio" / "penv" / "bin" / "pio")
        print(f"building {project.name} ({env})", flush=True)
        if subprocess.run([pio, "run", "-e", env], cwd=project, stdout=subprocess.DEVNULL, env={k: v for k, v in os.environ.items() if k != "PAGE_AS_WRITTEN"}).returncode or not path.is_file():
            sys.exit(f"the build of {project} failed: nothing published")
    image = Path(path).read_bytes()
    version = ota_package.app_info(image)[1].decode(errors="replace")
    if version != f"{release()}+{tag}":
        sys.exit(f"{path} is {version}, but the checkout is {release()}: an old build")
    if ota_package.has_made_up_app(image):
        sys.exit("its page has a made-up Client ID at Spotify: put ours, or none, in web/js/spotify.js (SPOT_APP)")
    return image


def git(*args, data=None):
    r = subprocess.run(["git", *args], cwd=HERE, input=data, capture_output=True)
    if r.returncode:
        sys.exit(f"git {' '.join(args[:2])}: {r.stderr.decode().strip()}")
    return r.stdout


def published(remote):
    """(branch commit or None, latest.json or None, {file name in packages/: bytes})."""
    r = subprocess.run(["git", "fetch", "-q", remote, f"refs/heads/{BRANCH}"], cwd=HERE, capture_output=True)
    if r.returncode:
        if b"couldn't find remote ref" in r.stderr:
            return None, None, {}
        sys.exit(f"git fetch {remote} {BRANCH}: {r.stderr.decode().strip()}")
    head = git("rev-parse", "FETCH_HEAD").decode().strip()
    ref = head
    latest = json.loads(git("show", f"{ref}:latest.json"))
    packages = {}
    for line in git("ls-tree", "--full-tree", f"{ref}:packages").decode().splitlines():
        name = line.split("\t", 1)[1]
        packages[name] = git("show", f"{ref}:packages/{name}")
    return head, latest, packages


def local_images(skip_id):
    """The images this machine built last, newest first."""
    cache = ota_package.IMAGE_CACHE
    if not cache.is_dir():
        return []
    paths = sorted(cache.glob("*.bin"), key=lambda p: p.stat().st_mtime, reverse=True)
    return [p.read_bytes() for p in paths if p.stem != skip_id]


def listing(name, data):
    """What latest.json says about one package file."""
    return {
        "package": f"packages/{name}",
        "bytes": len(data),
        "parts": [{"kind": "full" if p[0] == ota_package.KIND_FULL else "delta", "bytes": p[2],
                   **({"from": p[4].hex()} if p[0] == ota_package.KIND_DELTA else {})}
                  for p in ota_package.parse(data)],
    }


def describe(data, image, commit, notes, history, protocol, min_station_protocol):
    elf_id, version = ota_package.app_info(image)
    entry = {
        "version": version.decode(errors="replace"),
        "id": elf_id.hex(),
        "commit": commit,
        "date": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "notes": notes,
    }
    return {
        **entry,
        "protocol": protocol,
        "min_station_protocol": min_station_protocol,
        **listing(f"{elf_id.hex()}.c5u", data),
        "history": [entry] + [h for h in history if h.get("id") != entry["id"]][:HISTORY - 1],
    }


def station_entry(a, key, commit, latest, packages, protocol, min_timer_protocol):
    """latest.json's "station" and its package as (entry, {file name: bytes}): the
    build given with --station, else what was published before (or none)."""
    before = (latest or {}).get("station")
    if not a.station:
        name = f"{before['id']}.c5u" if before else None
        if name in packages:
            return before, {name: packages[name]}
        return None, {}
    image = built(STATION, None if a.station is True else a.station)
    elf_id, version = ota_package.app_info(image)
    if image[12] | image[13] << 8 != ota_package.STATION_CHIP:
        sys.exit(f"{a.station} is not a base station build (ESP32-S3)")
    version = version.decode(errors="replace")
    if before and before["id"] != elf_id.hex() and before["version"] == version:
        sys.exit(f"base station {version} is already published as another build: raise PROJECT_VER in CMakeLists.txt")
    data = ota_package.package(key, image, pack=ota_package.smallest)
    item = {
        "version": version,
        "id": elf_id.hex(),
        "commit": commit,
        "date": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "notes": a.station_notes,
    }
    prev_history = (before or {}).get("history")
    if prev_history is None and before:
        prev_history = [{k: before[k] for k in ("version", "id", "commit", "date", "notes") if k in before}]
    entry = {
        **item,
        "protocol": protocol,
        "min_timer_protocol": min_timer_protocol,
        "package": f"packages/{elf_id.hex()}.c5u",
        "bytes": len(data),
        "history": [item] + [h for h in (prev_history or []) if h.get("id") != item["id"]][:HISTORY - 1],
    }
    return entry, {f"{elf_id.hex()}.c5u": data}


def source_commit(allow_dirty):
    commit = git("rev-parse", "HEAD").decode().strip()
    if git("status", "--porcelain", "--untracked-files=no").strip():
        if not allow_dirty:
            sys.exit("the checkout has uncommitted changes: commit them (or --allow-dirty to publish anyway)")
        return commit[:12] + "-dirty"
    if not git("branch", "-r", "--contains", commit).strip():
        sys.exit(f"commit {commit[:12]} is on no remote branch: push it first, so the commit published can be seen")
    return commit[:12]


def tree(entries):
    """A git tree of (mode, kind, object, name), written to the object store."""
    text = "".join(f"{m} {k} {o}\t{n}\n" for m, k, o, n in sorted(entries, key=lambda e: e[3]))
    return git("mktree", data=text.encode()).decode().strip()


def blob(data):
    return git("hash-object", "-w", "--stdin", data=data).decode().strip()


def publish(a):
    if (a.image or a.station not in (None, True)) and not a.allow_dirty:
        sys.exit("nothing says which commit an image given by name was built from: leave it out to have it built "
                 "(or --allow-dirty to publish it anyway)")
    try:
        import zopfli.zlib  # noqa: F401 (ota_package.smallest)
    except ImportError:
        sys.exit("zopfli missing: pip install -r firmware/requirements-build.txt")
    if page_short.NO_PACKAGE:
        sys.exit("a release is not built on this Mac: its web page would be about 16 kB larger (tools/page_short.py)")
    commit = source_commit(a.allow_dirty)
    if (a.image or a.station not in (None, True)) and not commit.endswith("-dirty"):
        commit = commit[:12] + "-dirty"
    image = built(TIMER, a.image)
    elf_id, version = ota_package.app_info(image)
    elf_id, version = elf_id.hex(), version.decode(errors="replace")
    head, latest, packages = published(a.remote)
    if latest and latest.get("id") == elf_id:
        sys.exit(f"{elf_id} is already the latest published")
    history = latest.get("history", []) if latest else []
    # The page shows the version: two builds by one name could not be told
    # apart, and an older one would look like the newest.
    if any(h.get("version") == version for h in history):
        sys.exit(f"{version} is already published as another build: raise PROJECT_VER in CMakeLists.txt")
    ids = [n[:-4] for n in packages if n.endswith(".c5u") and not n.endswith(".deltas.c5u")]
    order = [h["id"] for h in history if h.get("id") in ids]
    order += [i for i in ids if i not in order]
    station_id = ((latest or {}).get("station") or {}).get("id")
    order = [i for i in order if i != station_id]   # the base station's image: no base for the timer's deltas
    first = []
    if a.delta_first:
        if a.delta_first not in order:
            sys.exit(f"--delta-first {a.delta_first}: no such timer package is published ({', '.join(order) or 'none'})")
        first = [a.delta_first]
    bases = []
    for i in first + [i for i in order if i not in first]:
        try:
            bases.append(ota_package.whole_image(packages[f"{i}.c5u"]))
        except ota_package.Error as e:
            print(f"note: packages/{i}.c5u left out of the deltas: {e}")
    bases += local_images(elf_id)
    try:
        import detools  # noqa: F401 (needed for the deltas)
    except ImportError:
        print("note: detools missing (requirements-build.txt): the whole image only")
        bases = []
    proto = gate_protocol()
    min_st = proto if a.min_station_protocol is None else a.min_station_protocol
    min_tm = 1 if a.min_timer_protocol is None else a.min_timer_protocol
    key = ota_package.load_private_key()
    data, larger = ota_package.packages_to_publish(key, image, bases, ota_package.smallest)
    if a.delta_first and not any(p[0] == ota_package.KIND_DELTA and p[4].hex() == a.delta_first
                                 for p in ota_package.parse(larger or data)):
        sys.exit(f"the changes from {a.delta_first} do not fit beside the whole image: nothing published")
    info = describe(data, image, commit, a.notes, history, proto, min_st)
    if larger:
        info["delta_package"] = listing(f"{elf_id}.deltas.c5u", larger)
    if len(data) > ota_package.ALPHA9_ROOM:
        print(f"note: {len(data)} bytes: a base station on alpha.9 cannot take this timer update; it has to be "
              "updated first")
    station, station_pkg = station_entry(a, key, commit, latest, packages, proto, min_tm)
    if station:
        if station.get("protocol", 1) < min_st:
            sys.exit(f"published base station protocol {station.get('protocol', 1)} is older than timer's "
                     f"min_station_protocol {min_st}: publish the base station too (--station)")
        info["station"] = station
        print(f"base station {station['version']} {station['id']}: whole, {station['bytes']} bytes")
    text = json.dumps(info, indent=1) + "\n"
    print(text, end="")
    ota_package.show(larger or data)
    kept = [i for i in order if i != elf_id and f"{i}.c5u" not in station_pkg][:KEEP - 1]
    print(f"keeps {len(kept)} older package(s): {', '.join(kept) or 'none'}")
    if not a.push:
        print(f"not published: add --push to replace {BRANCH} on {a.remote}")
        return
    files = {f"{elf_id}.c5u": data, **station_pkg}
    if larger:
        files[f"{elf_id}.deltas.c5u"] = larger
    for i in kept:
        files.update({n: packages[n] for n in (f"{i}.c5u", f"{i}.deltas.c5u") if n in packages})
    pkgs = [("100644", "blob", blob(d), n) for n, d in files.items()]
    root = tree([("100644", "blob", blob(text.encode()), "latest.json"), ("040000", "tree", tree(pkgs), "packages")])
    new = git("commit-tree", root, "-m", f"Firmware {info['version']} ({elf_id[:8]}) from {commit}").decode().strip()
    lease = f"--force-with-lease=refs/heads/{BRANCH}:{head or ''}"
    if subprocess.run(["git", "push", lease, a.remote, f"{new}:refs/heads/{BRANCH}"], cwd=HERE).returncode:
        sys.exit("push failed: nothing published")
    print(f"published to {BRANCH}. raw.githubusercontent.com may serve the old latest.json for about five"
          " minutes; ota_publish.py --check reads it back")


def fetch(url):
    req = urllib.request.Request(url, headers={"Origin": ORIGIN})
    with urllib.request.urlopen(req, timeout=30) as r:
        return r.read(), r.headers.get("Access-Control-Allow-Origin")


def check():
    """Reads latest.json and its package as the page does, and checks them."""
    body, cors = fetch(RAW + "latest.json")
    latest = json.loads(body)
    print(f"latest.json: {latest['version']} {latest['id']} from {latest['commit']}, {latest['date']}")
    problems = []
    if cors != "*":
        problems.append(f"the page may not read latest.json (CORS: {cors})")
    if latest["bytes"] > ota_package.ALPHA9_ROOM:   # said when it was published, too
        print(f"note: a base station on alpha.9 cannot take this timer update of {latest['bytes']} bytes; it has to be updated first")
    for entry, room in ((latest, ota_package.PACKAGE_ROOM), (latest.get("delta_package"), ota_package.DELTAS_ROOM)):
        if not entry:
            continue
        name = entry["package"]
        data, cors_pkg = fetch(RAW + name)
        ota_package.show(data)
        if cors_pkg != "*":
            problems.append(f"the page may not read {name} (CORS: {cors_pkg})")
        if len(data) != entry["bytes"]:
            problems.append(f"{name} is {len(data)} bytes, latest.json says {entry['bytes']}")
        if len(data) > room:
            problems.append(f"{name} is {len(data)} bytes, more than {room}")
        try:
            if ota_package.app_info(ota_package.whole_image(data))[0].hex() != latest["id"]:
                problems.append(f"{name} carries another image than latest.json names")
            if not ota_package.signed_by(data, ota_package.public_bytes(ota_package.load_private_key())):
                problems.append(f"{name} is not signed with this machine's key: the timer would refuse it")
        except ota_package.Error as e:
            problems.append(f"{name}: {e}")
    station = latest.get("station")
    if station:
        sdata, cors_st = fetch(RAW + station["package"])
        print(f"base station: {station['version']} {station['id']}, {len(sdata)} bytes")
        try:
            image = ota_package.whole_image(sdata)
            if cors_st != "*":
                problems.append(f"the page may not read the base station's package (CORS: {cors_st})")
            if len(sdata) != station["bytes"] or ota_package.app_info(image)[0].hex() != station["id"]:
                problems.append("the base station's package does not match latest.json")
            if image[12] | image[13] << 8 != ota_package.STATION_CHIP:
                problems.append("the base station's package is not an ESP32-S3 image")
            if not ota_package.signed_by(sdata, ota_package.public_bytes(ota_package.load_private_key())):
                problems.append("the base station's package is not signed with this machine's key")
            if station.get("protocol", 1) < latest.get("min_station_protocol", 1):
                problems.append("the published base station's protocol is older than the timer's min_station_protocol")
        except ota_package.Error as e:
            problems.append(f"base station: {e}")
    if problems:
        sys.exit("\n".join(problems))
    print("good: the page can fetch it, and the timer" + (" and the base station take" if station else " takes") + " it")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", nargs="?", default=None, help="publish this image instead of building it (--allow-dirty)")
    ap.add_argument("--notes", default="", help="what is new, as the update page lists it: items split by \";\"")
    ap.add_argument("--station", nargs="?", const=True, default=None, metavar="IMAGE",
                    help="publish the base station's firmware too")
    ap.add_argument("--station-notes", default="", help="what is new in the base station, items split by \";\"")
    ap.add_argument("--min-station-protocol", type=int, default=None,
                    help="oldest base station protocol compatible with this timer (default: gate_link.h kProtocol)")
    ap.add_argument("--min-timer-protocol", type=int, default=None,
                    help="oldest timer protocol compatible with this base station (default: 1)")
    ap.add_argument("--delta-first", metavar="ID",
                    help="the published timer build whose changes go in before any other's, when not all fit; "
                         "nothing is published without them (default: the newest, if it fits)")
    ap.add_argument("--remote", default="origin")
    ap.add_argument("--push", action="store_true", help="publish it (otherwise only show it)")
    ap.add_argument("--allow-dirty", action="store_true", help="publish from a checkout with uncommitted changes, or an image given by name")
    ap.add_argument("--check", action="store_true", help="read the published firmware back as the page does")
    a = ap.parse_args()
    try:
        check() if a.check else publish(a)
    except ota_package.Error as e:
        sys.exit(f"ota_publish: {e}")


if __name__ == "__main__":
    main()
