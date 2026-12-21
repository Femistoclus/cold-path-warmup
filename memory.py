#!/usr/bin/env python3
"""Summary of the memory.sh series: reads after a pause, and the replay with and without a sleeping DRAM.

Usage: python3 memory.py results/memory-...
"""
import csv
import glob
import os
import re
import sys
from collections import defaultdict
from statistics import mean, median

SLOW_READ_NS, SLOW_EVENT_NS = 500, 1100
WARM_UP_NS, SILENCE_NS = 30 * 10**9, 1_200_000


def quantile(xs, p):
    xs = sorted(xs)
    at = (len(xs) - 1) * p
    i = int(at)
    return xs[i] + (xs[min(i + 1, len(xs) - 1)] - xs[i]) * (at - i)


def probe(path):
    cells = defaultdict(list)
    with open(path) as f:
        for r in csv.DictReader(f):
            cells[r["level"], int(r["pause_us"])].append(float(r["ns"]))
    print(f"\n{os.path.basename(path)}\nlevel  pause, us  median, ns  slow reads")
    for (level, us), ns in sorted(cells.items()):
        print(f"{level:5} {us:10} {median(ns):11.0f} {mean(x > SLOW_READ_NS for x in ns):11.0%}")


def replay(path):
    """Events that follow a silence of the whole feed, p99 of the watched pair, p99.9 of the others."""
    with open(path) as f:
        rows = [{k: int(v) for k, v in r.items()} for r in csv.DictReader(f)]
    begin = rows[0]["deadline_ns"] + WARM_UP_NS
    full = [r["done_ns"] - r["deadline_ns"] for r in rows]
    late = [i for i in range(1, len(rows)) if rows[i]["deadline_ns"] >= begin
            and rows[i]["deadline_ns"] - rows[i - 1]["deadline_ns"] >= SILENCE_NS]
    watched = [x for x, r in zip(full, rows) if r["deadline_ns"] >= begin and r["target"]]
    others = [x for x, r in zip(full, rows) if r["deadline_ns"] >= begin and not r["target"]]
    return dict(slow=mean(rows[i]["handled_ns"] - rows[i]["published_ns"] > SLOW_EVENT_NS for i in late),
                after_silence=mean(full[i] for i in late), p99=quantile(watched, .99),
                others_p999=quantile(others, .999) if others else float("nan"))


if __name__ == "__main__":
    folder = sys.argv[1]
    for p in sorted(glob.glob(f"{folder}/probe-*.csv")):
        probe(p)
    runs = defaultdict(list)
    for p in sorted(glob.glob(f"{folder}/*.csv")):
        if m := re.fullmatch(r"((?:one|all)-.+)-\d+\.csv", os.path.basename(p)):
            runs[m[1]].append(replay(p))
    print(f"\n{'run':18} {'slow':>6} {'after silence':>14} {'p99':>7} {'others p99.9':>13}")
    for name, cells in runs.items():
        m = {k: mean(c[k] for c in cells) for k in cells[0]}
        print(f"{name:18} {m['slow']:6.0%} {m['after_silence']:14.0f} {m['p99']:7.0f} {m['others_p999']:13.0f}")
