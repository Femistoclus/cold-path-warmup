#!/usr/bin/env python3
"""Summary of the parts.sh series: which part of the core's state makes the first call after a pause slow.

Every event of the watched pair is measured in every arm, so an arm is compared with `base` on the same events. The
95% intervals treat ten consecutive stretches of the recording as independent.

Usage: python3 parts.py results/parts-...
"""
import csv
import glob
import os
import sys
from collections import defaultdict
from statistics import mean

ARMS = ["base", "base2", "tlb", "data", "code", "both", "full", "hot"]
WARM_UP_NS, PAUSE_NS, CLIP_NS = 10 * 10**9, 10**6, 5000
CHUNKS, T95 = 10, 2.262


def load(path):
    """Rows after a pause of 1 ms or more whose restoring ended before the deadline: index → row."""
    with open(path) as f:
        rows = [{k: v if k in ("arm", "type") else int(v) for k, v in r.items()} for r in csv.DictReader(f)]
    first = rows[0]["deadline_ns"]
    good = {}
    for i in range(1, len(rows)):
        r = rows[i]
        if (r["deadline_ns"] - first >= WARM_UP_NS and r["deadline_ns"] - rows[i - 1]["deadline_ns"] >= PAUSE_NS
                and 0 < r["restore_end_ns"] <= r["deadline_ns"]):
            good[i] = r | {"at": r["deadline_ns"] - first - WARM_UP_NS}
    return good


def interval(xs):
    m = mean(xs)
    half = T95 * (sum((x - m)**2 for x in xs) / (len(xs) - 1) / len(xs))**.5
    return m, m - half, m + half


def timing(paths):
    value, at = defaultdict(lambda: defaultdict(list)), {}
    for path in paths:
        for i, r in load(path).items():
            value[r["arm"]][i].append(min(r["handled_ns"] - r["entry_ns"], CLIP_NS))
            at[i] = r["at"]
    cycles = len(paths) // len(ARMS)
    events = [i for i in at if all(len(value[a][i]) == cycles for a in ARMS)]
    v = {a: {i: mean(value[a][i]) for i in events} for a in ARMS}
    width = max(at[i] for i in events) // CHUNKS + 1
    print(f"{len(events)} events, {cycles} measurements each\n{'arm':6} {'handler':>8} {'saves':>6}  95%")
    for a in ARMS:
        chunks = defaultdict(list)
        for i in events:
            chunks[at[i] // width].append(v["base"][i] - v[a][i])
        m, low, high = interval([mean(c) for c in chunks.values()])
        print(f"{a:6} {mean(v[a].values()):8.0f} {m:6.0f}  [{low:.0f}; {high:.0f}]")


def counters(path):
    sums = defaultdict(list)
    rows = load(path).values()
    names = list(next(iter(rows)))[10:-1]
    for r in rows:
        sums["base" if r["arm"] == "base2" else r["arm"]].append([r[k] for k in names])
    print(f"\n{os.path.basename(path)[6:-4]:14}" + "".join(f"{n:>18}" for n in names))
    for a in ARMS:
        if a in sums:
            print(f"{a:14}" + "".join(f"{mean(c):18.2f}" for c in zip(*sums[a])))


if __name__ == "__main__":
    folder = sys.argv[1]
    timing(sorted(glob.glob(f"{folder}/time-*.csv")))
    for p in sorted(glob.glob(f"{folder}/count-*.csv")):
        counters(p)
