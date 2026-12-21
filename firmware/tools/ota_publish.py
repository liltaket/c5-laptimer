#!/usr/bin/env python3
"""Publishes a signed update package where the base station's update page
looks for new firmware: the branch firmware-updates of this repository, as
latest.json and update.c5u, read through raw.githubusercontent.com (which,
unlike release downloads, lets a page fetch them).

    ota_publish.py [update.c5u] [--notes TEXT]          # shows what it would publish
    ota_publish.py [update.c5u] [--notes TEXT] --push   # publishes it

The branch holds one commit, replaced on each publish, so old packages do not
pile up in the repository. The package is the build's
(.pio/build/c5laptimer/update.c5u), signed on this machine: the key never
leaves it. latest.json:

    {"version": "...", "id": "<ELF id, hex>", "commit": "<git commit>",
     "date": "<UTC>", "bytes": N, "notes": "...",
     "parts": [{"kind": "full"|"delta", "from": "<ELF id>", "bytes": N}, ...]}
"""
import argparse
import datetime
import json
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import ota_package  # noqa: E402

BRANCH = "firmware-updates"
DEFAULT_PACKAGE = HERE.parent / ".pio" / "build" / "c5laptimer" / "update.c5u"


def git(*args, data=None):
    return subprocess.run(["git", *args], cwd=HERE, input=data, capture_output=True, check=True).stdout


def describe(data, notes):
    parts = ota_package.parse(data)
    kind, _, _, elf_id, _, version = parts[0]
    if kind != ota_package.KIND_FULL:
        raise ota_package.Error("the package does not start with the whole image")
    commit = git("rev-parse", "--short=12", "HEAD").decode().strip()
    if git("status", "--porcelain", "--untracked-files=no").strip():
        commit += "-dirty"
    return {
        "version": version.decode(errors="replace"),
        "id": elf_id.hex(),
        "commit": commit,
        "date": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "bytes": len(data),
        "notes": notes,
        "parts": [{"kind": "full" if p[0] == ota_package.KIND_FULL else "delta", "bytes": p[2],
                   **({"from": p[4].hex()} if p[0] == ota_package.KIND_DELTA else {})} for p in parts],
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("package", nargs="?", default=DEFAULT_PACKAGE)
    ap.add_argument("--notes", default="", help="one line the update page shows")
    ap.add_argument("--remote", default="origin")
    ap.add_argument("--push", action="store_true", help="publish it (otherwise only show it)")
    a = ap.parse_args()
    data = Path(a.package).read_bytes()
    try:
        latest = describe(data, a.notes)
    except ota_package.Error as e:
        sys.exit(f"{a.package}: {e}")
    text = json.dumps(latest, indent=1) + "\n"
    print(text, end="")
    if latest["commit"].endswith("-dirty"):
        print("note: built from a checkout with uncommitted changes")
    if not a.push:
        print(f"not published: add --push to replace {BRANCH} on {a.remote}")
        return
    blob_json = git("hash-object", "-w", "--stdin", data=text.encode()).decode().strip()
    blob_pkg = git("hash-object", "-w", "--stdin", data=data).decode().strip()
    tree = git("mktree", data=f"100644 blob {blob_json}\tlatest.json\n100644 blob {blob_pkg}\tupdate.c5u\n".encode())
    tree = tree.decode().strip()
    message = f"Firmware {latest['version']} ({latest['id'][:8]}) from {latest['commit']}"
    commit = git("commit-tree", tree, "-m", message).decode().strip()
    subprocess.run(["git", "push", "--force", a.remote, f"{commit}:refs/heads/{BRANCH}"], cwd=HERE, check=True)
    print(f"published to {BRANCH}: the update page sees it within about five minutes")


if __name__ == "__main__":
    main()
