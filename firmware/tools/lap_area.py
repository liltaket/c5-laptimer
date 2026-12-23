"""Fails the build if the laps' area on flash (src/lap_flash.cpp) meets a
partition of partitions.csv or goes past the end of the flash."""
import csv
import re
import sys
from pathlib import Path

FLASH = 4 * 1024 * 1024


def number(text):
    text = text.strip()
    scale = {"K": 1024, "M": 1024 * 1024}.get(text[-1:].upper(), 1)
    return int(text[:-1] if scale > 1 else text, 0) * scale


def problems(source, table):
    start, size = (int(re.search(rf"constexpr uint32_t {name} = (0x[0-9A-Fa-f]+);", source).group(1), 16)
                   for name in ("kFrom", "kSize"))
    found = [] if start + size <= FLASH else ["it goes past the end of the flash"]
    rows = [row for row in csv.reader(table.splitlines()) if row and not row[0].lstrip().startswith("#")]
    if not rows:
        found.append("no partitions read")
    for row in rows:
        at, n = number(row[3]), number(row[4])
        if start < at + n and at < start + size:
            found.append(f"it meets the partition {row[0].strip()}")
    # The bootloader and the table itself.
    if start < 0x9000:
        found.append("it meets the partition table")
    return found


def check(project):
    wrong = problems((project / "src/lap_flash.cpp").read_text(), (project / "partitions.csv").read_text())
    for problem in wrong:
        print(f"lap_area: the laps' area on flash: {problem}")
    return not wrong


if __name__ == "__main__":
    sys.exit(0 if check(Path(__file__).resolve().parent.parent) else 1)
elif "Import" in globals():
    Import("env")  # noqa: F821 (SCons)
    if not check(Path(env.subst("$PROJECT_DIR"))):  # noqa: F821
        env.Exit(1)  # noqa: F821
