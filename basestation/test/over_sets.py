"""What test_pairs measures, over many sets of random numbers: test/run.sh sets [how many]

test/run.sh takeovers [how many]: the tests of who has the timer. Those must
hold with every set: exit 1 when a check fails.

A limit in a test holds for the one set that it gets. This states the middle
and the worst of many, and which checks fail with how many of them. It has no
limits of its own, and a check that fails is no error here: exit 1 only when
the program itself stops. Built without the sanitizers that run.sh has.
"""
import collections
import re
import statistics
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

program, sets, which = sys.argv[1], int(sys.argv[2]), sys.argv[3:]


def run(number):
    return subprocess.run([program, str(number), *which], capture_output=True, text=True)


figures, failed, stopped = collections.defaultdict(list), collections.defaultdict(set), []
with ThreadPoolExecutor(4) as pool:
    for number, done in enumerate(pool.map(run, range(1, sets + 1)), 1):
        if done.returncode and not (which and done.returncode == 1):
            stopped.append(f"set {number}: exit {done.returncode} {done.stderr[-300:]}")
        for line in done.stdout.splitlines():
            if line.startswith("figure|"):
                _, what, value = line.split("|")
                figures[what].append((float(value), number))
            elif line.startswith("FAIL "):
                failed[re.sub(r"^FAIL \S*/", "", line)].add(number)
print(f"{sets} sets of random numbers: of each figure the middle, one in twenty is over, the worst (its set)")
for what, values in figures.items():
    values.sort()
    worst, number = values[-1]
    print(f"  {what}: {statistics.median(v for v, _ in values):.2f}, {values[len(values) * 95 // 100][0]:.2f}, {worst:.2f} ({number})")
for check, numbers in failed.items():
    named = ", ".join(map(str, sorted(numbers)[:10])) + (" ..." if len(numbers) > 10 else "")
    print(f"  not within its limit with {len(numbers)} of {sets} (set {named}): {check}")
if not failed and not stopped:
    print("  every check holds with all of them")
for line in stopped:
    print(f"STOPPED, so what it says above is not the whole: {line}")
sys.exit(bool(stopped) or not figures or bool(which and failed))
