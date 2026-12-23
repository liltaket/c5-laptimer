"""Fails the build if an area of src/lap_flash.cpp (the laps, the power modes)
meets a partition of partitions.csv, the other area or the end of the flash."""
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
    def constant(name):
        return int(re.search(rf"constexpr uint32_t {name} = (0x[0-9A-Fa-f]+);", source).group(1), 16)

    areas = {"laps": (constant("kFrom"), constant("kSize")), "modes": (constant("kModesFrom"), constant("kModesSize"))}
    rows = [row for row in csv.reader(table.splitlines()) if row and not row[0].lstrip().startswith("#")]
    found = [] if rows else ["no partitions read"]
    for name, (start, size) in areas.items():
        taken = [(f"the partition {row[0].strip()}", number(row[3]), number(row[4])) for row in rows]
        taken += [("the partition table", 0, 0x9000)]   # the bootloader too
        taken += [(f"the area of the {other}", *area) for other, area in areas.items() if other != name]
        found += [f"{name}: meets {what}" for what, at, n in taken if start < at + n and at < start + size]
        if start + size > FLASH:
            found.append(f"{name}: goes past the end of the flash")
    return found


def check(project):
    wrong = problems((project / "src/lap_flash.cpp").read_text(), (project / "partitions.csv").read_text())
    for problem in wrong:
        print(f"lap_area: the area of the {problem}")
    return not wrong


if __name__ == "__main__":
    sys.exit(0 if check(Path(__file__).resolve().parent.parent) else 1)
elif "Import" in globals():
    Import("env")  # noqa: F821 (SCons)
    if not check(Path(env.subst("$PROJECT_DIR"))):  # noqa: F821
        env.Exit(1)  # noqa: F821
