"""Print descriptive tables for the paired sensitivity and recovery experiments."""
import argparse
import csv
import gzip
import json
from collections import defaultdict
from pathlib import Path
from statistics import median


def sensitivity(directory, aa):
    metadata = json.loads((directory / "metadata.json").read_text())
    if metadata["aa"] != aa:
        raise ValueError(f"{directory}: unexpected experiment type")
    groups = defaultdict(dict)
    with (directory / "samples.csv").open(newline="") as samples:
        for row in csv.DictReader(samples):
            arms = groups[row["pair"], int(row["repeat"])]
            arm = row["arm"]
            if arm in arms or arm not in ("A", "B"):
                raise ValueError(f"{directory}: invalid arm")
            expected_variant = "compact" if aa or arm == "A" else "wide"
            if row["variant"] != expected_variant:
                raise ValueError(f"{directory}: wrong variant")
            arms[arm] = row
    expected = {(p, i) for p in metadata["pairs"] for i in range(1, metadata["repeats"] + 1)}
    if groups.keys() != expected:
        raise ValueError(f"{directory}: incomplete experiment")
    out = defaultdict(list)
    for (name, _), arms in groups.items():
        a, b = (arms[k] for k in ("A", "B"))
        if a["checksum"] != b["checksum"] or a["operations"] != b["operations"]:
            raise ValueError(f"{directory}: unequal completed workload")
        unit = int(a["operations"])
        x, y = int(a["elapsed_ns"]) / unit, int(b["elapsed_ns"]) / unit
        out[name].append((x, y, y / x))
    return out


def recovery(directory):
    meta = json.loads((directory / "manifest.json").read_text())
    with gzip.open(directory / "pairs.csv.gz", "rt", newline="") as stream:
        rows = list(csv.DictReader(stream))
    measures = {}
    for row in rows:
        key = (int(row["seed"]), int(row["pair"]), row["comparison"], row["mode"], int(row["arm"]))
        if key in measures:
            raise ValueError(f"{directory}: duplicate sample")
        measures[key] = row
    processes = range(1, meta["processes"] + 1)
    pairs = range(1, meta["pairs"] + 1)
    modes = ("first", "eighth", "batch8", "split8")
    expected_count = len(processes) * len(pairs) * 2 * len(modes) * 2
    if len(rows) != expected_count:
        raise ValueError(f"{directory}: incomplete recovery experiment")
    print("\n| Интервал, мкс | Окно | Δ A/B, нс | Диапазон медиан процессов, нс | Δ A/A, нс |")
    print("|---:|---|---:|---:|---:|")
    for mode in modes:
        outcomes = {}
        for contrast in ("AA", "AB"):
            by_process = []
            for seed in processes:
                effects = []
                for pair in pairs:
                    a, b = [measures[seed, pair, contrast, mode, arm] for arm in (0, 1)]
                    if a["checksum"] != b["checksum"]:
                        raise ValueError(f"{directory}: unequal checksum")
                    effects.append(int(b["elapsed_ns"]) - int(a["elapsed_ns"]))
                by_process.append(median(effects))
            outcomes[contrast] = by_process
        ab = outcomes["AB"]
        print(f'| {meta["minimum_gap_us"]} | {mode} | {median(ab):g} | {min(ab):g}…{max(ab):g} | {median(outcomes["AA"]):g} |')
    gaps = [median(int(r["gap_ns"]) for r in rows if r["comparison"] == "AB" and int(r["arm"]) == a) / 1000
            for a in (0, 1)]
    # Same compact background and useful work, outer batch timer in both modes.
    observer = []
    for seed in processes:
        delta = []
        for pair in pairs:
            split, batch = [measures[seed, pair, "AB", mode, 0] for mode in ("split8", "batch8")]
            delta.append(int(split["elapsed_ns"]) - int(batch["elapsed_ns"]))
        observer.append(median(delta))
    print(f"\nФактическая медианная пауза A/B — {gaps[0]:.2f}/{gaps[1]:.2f} мкс. "
          f"Дополнительные границы часов за 8 вызовов — {median(observer):g} нс "
          f"(медианы процессов {min(observer):g}…{max(observer):g} нс).")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ab", type=Path, required=True)
    parser.add_argument("--aa", type=Path, required=True)
    parser.add_argument("--recovery", type=Path, nargs="*", default=[])
    args = parser.parse_args()
    ab, aa = sensitivity(args.ab, False), sensitivity(args.aa, True)
    if ab.keys() != aa.keys():
        parser.error("A/B and A/A cases differ")
    print("| Нагрузка | A, нс/оп | B, нс/оп | B/A | Диапазон пар B/A | Медиана A/A | Диапазон A/A |")
    print("|---|---:|---:|---:|---:|---:|---:|")
    for name, entries in sorted(ab.items()):
        x, y, ratios = zip(*entries)
        noise = [p[2] for p in aa[name]]
        print(f"| {name} | {median(x):.3f} | {median(y):.3f} | {median(ratios):.3f} | "
              f"{min(ratios):.3f}…{max(ratios):.3f} | {median(noise):.3f} | {min(noise):.3f}…{max(noise):.3f} |")
    for directory in args.recovery:
        recovery(directory)


if __name__ == "__main__":
    main()
